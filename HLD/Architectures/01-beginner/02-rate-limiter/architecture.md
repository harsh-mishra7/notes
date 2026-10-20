# Rate Limiter — Architecture

## Brief

**A distributed rate-limiting system decides, for every incoming API request, whether this client is still within its allowed rate — consistently across many gateway servers and regions, in about a millisecond.**

The algorithms (token bucket, sliding window, ...) and the basic Redis trick are covered in [Rate limiter](../../../basics/06-building-blocks/07-rate-limiter.md). This note designs the **whole system around them**: where the check runs, where the rules come from, how counters are stored and sharded, what happens when Redis dies, how it works across regions, and how you know it's working.

---

## The analogy that makes it click

**A rate-limiting system is a chain of stadium entry gates sharing one ticket scanner database.**

- Each **gate** (API gateway instance) checks people as they arrive. A fan can try any gate, so gates can't keep their own private tally — they all ask the **central scanner** (Redis) "how many times has this ticket been used?"
- The **rulebook** (rules service) says "season-ticket holders: unlimited re-entry; day passes: 2 entries". Management can change it without rebuilding the gates.
- If the scanner network goes down, the gates must decide: **wave everyone through** (fail open — keep the game going) or **stop everyone** (fail closed — stay safe).
- A **control room** (monitoring) watches how many people are being turned away, so a wrong rule doesn't silently lock out real fans.

---

## Requirements

### Functional

| # | Requirement |
|---|---|
| F1 | Limit requests by **key**: API key, user ID, IP, or a combination with route (e.g. `user × POST /login`) |
| F2 | Support **multiple rules per request** (per-user limit *and* per-IP limit *and* a global per-endpoint limit) |
| F3 | Rules are **configurable at runtime** without redeploying gateways (plans, tiers, overrides for one customer) |
| F4 | Rejected requests get **`429`** with `Retry-After` and `X-RateLimit-*` headers |
| F5 | **Shadow (dry-run) mode**: log would-be rejections without enforcing |

### Non-functional

| Requirement | Target |
|---|---|
| **Low added latency** | p99 ≤ ~2 ms per request — it's on every call ([latency vs throughput](../../../basics/03-core-scalability-concepts/02-latency-vs-throughput.md)) |
| **High availability** | The limiter must never be the reason the API is down |
| **Accuracy** | Approximately right is OK (a few % over the limit for a moment is fine); 10x over is not |
| **Scalability** | Millions of checks per second, horizontally |
| **Multi-region** | Works when a client's traffic hits several regions |
| **Observability** | Per-rule allow/deny metrics, alerts on spikes in 429s |

---

## Back-of-the-envelope estimation

Assumptions for a large public API — **illustrative numbers, not any specific company's**.

**Traffic**

```
Peak API traffic:          1,000,000 req/s across all gateways
Rules checked per request: ~2   (per-API-key + per-IP)
Counter operations:        1 M × 2 = 2 M Redis ops/s at peak
```

**Redis sizing (throughput)**

```
Planning figure:  ~100k scripted ops/s per Redis primary
                  (rough; depends heavily on script size and hardware)
Primaries needed: 2 M / 100k = 20
With ~50% headroom → ~30–40 primaries, each with 1 replica
```

**Redis sizing (memory)**

```
Active clients in any window:  10 M
Keys:                          10 M × 2 rules = 20 M keys
Per key (token bucket hash: tokens + last_refill, key name, overhead): ~150 B
Memory:                        20 M × 150 B ≈ 3 GB
```

**Takeaway:** memory is trivial; the cluster is sized for **operations per second and latency**, not storage. Keys expire on their own, so nothing grows forever.

**Rules:** a few thousand rules × ~1 KB ≈ a few MB — small enough to hold in every gateway's memory.

**Latency budget**

```
Gateway → Redis round trip, same zone:  ~0.2–0.5 ms
Lua script execution:                    tens of µs
Budget per check (p99):                  ~2 ms
Hard timeout:                            ~5 ms → then apply failure policy
```

---

## API design

The rate limiter is internal infrastructure, so it has two kinds of API: the **decision** API used on every request, and the **admin** API used to manage rules.

### 1. Decision API (only if run as a separate service — see Deep dive 1)

```http
POST /v1/ratelimit/check
{
  "domain": "public_api",
  "descriptors": [
    { "api_key": "ak_live_92f1", "route": "POST /v1/payments" },
    { "ip": "203.0.113.7" }
  ],
  "cost": 1
}
```

```json
{
  "allowed": false,
  "results": [
    { "rule_id": "pro-tier-payments", "limit": 1000, "remaining": 0, "reset_at": 1792500060 },
    { "rule_id": "per-ip-default",    "limit": 5000, "remaining": 4210, "reset_at": 1792500060 }
  ],
  "retry_after_s": 12
}
```

`cost` lets expensive calls (a bulk export) consume more than one token.

### 2. What the client sees ([HTTP](../../../basics/01-networking-fundamentals/03-http-https.md))

```http
HTTP/1.1 429 Too Many Requests
Retry-After: 12
X-RateLimit-Limit: 1000
X-RateLimit-Remaining: 0
X-RateLimit-Reset: 1792500060
```

Successful responses carry the same `X-RateLimit-*` headers so clients can slow down *before* hitting the wall. Well-behaved clients back off with jitter on 429 ([retries & timeouts](../../../basics/05-distributed-systems-theory/04-idempotency-retries-timeouts.md)).

### 3. Rules admin API

```http
PUT /v1/rules/pro-tier-payments
{
  "domain": "public_api",
  "match":    { "plan": "pro", "route": "POST /v1/payments" },
  "key_by":   ["api_key"],
  "algorithm": "token_bucket",
  "rate":     { "limit": 1000, "period": "1m", "burst": 200 },
  "mode":     "enforce",              // or "shadow"
  "on_store_failure": "fail_open"     // or "fail_closed"
}
```

Plus `GET /v1/rules`, `DELETE /v1/rules/{id}`, and `PUT /v1/overrides/{api_key}` for one-off customer exceptions.

---

## Data model

### Rules — source of truth (SQL, e.g. Postgres)

| Column | Notes |
|---|---|
| `rule_id` (PK) | `pro-tier-payments` |
| `domain` | Groups rules per product/API |
| `match` | JSON: plan, route, method |
| `key_by` | Which request attributes form the counter key |
| `algorithm`, `limit`, `period`, `burst` | Algorithm parameters |
| `mode` | `enforce` / `shadow` |
| `on_store_failure` | `fail_open` / `fail_closed` |
| `version`, `updated_by`, `updated_at` | Audit trail, rollback |

SQL fits: small data, needs validation, audit history, and transactional edits. It's **not on the hot path** — gateways read a cached copy.

### Counters — Redis cluster ([caching](../../../basics/06-building-blocks/03-caching.md) used as a shared state store)

```
Token bucket:
  key:    rl:{ak_live_92f1}:pro-tier-payments
  value:  HASH { tokens: 143.5, ts: 1792500048123 }
  TTL:    ~ time to refill a full bucket (key vanishes when idle)

Sliding window counter:
  key:    rl:{ak_live_92f1}:per-min:29875000      ← window number
  value:  integer
  TTL:    2 × window
```

- The `{...}` part is a Redis Cluster **hash tag**: all keys with the same tag land on the same slot, so one Lua script can check several rules for the same client atomically.
- Keys are spread across shards by hashing ([consistent hashing](../../../basics/05-distributed-systems-theory/03-consistent-hashing.md) — Redis Cluster uses fixed hash slots, the same idea).

---

## High-level architecture

```
                 ┌──────────────────────────────────────────────┐
  Clients ─────► │ CDN / WAF:  coarse per-IP flood limits       │
                 └───────────────────────┬──────────────────────┘
                                         ▼
                              ┌─────────────────────┐
                              │   Load balancer     │
                              └──────────┬──────────┘
                  ┌──────────────────────┼──────────────────────┐
                  ▼                      ▼                      ▼
        ┌───────────────────┐  ┌───────────────────┐  ┌───────────────────┐
        │  API gateway  #1  │  │  API gateway  #2  │  │  API gateway  #N  │
        │ ┌───────────────┐ │  │                   │  │                   │
        │ │ RL middleware │ │  │   (same as #1)    │  │   (same as #1)    │
        │ │ • rules cache │ │  │                   │  │                   │
        │ │ • deny cache  │ │  │                   │  │                   │
        │ │ • fallback    │ │  │                   │  │                   │
        │ │   local limit │ │  │                   │  │                   │
        │ └───────────────┘ │  │                   │  │                   │
        └───┬──────────┬────┘  └────────┬──────────┘  └─────────┬─────────┘
            │          │ allowed        │                       │
            │          ▼                ▼                       ▼
            │    ┌──────────────────────────────────────────────────┐
            │    │            Backend services                      │
            │    └──────────────────────────────────────────────────┘
            │ Lua check (1 round trip)
            ▼
   ┌─────────────────────────────────────────────┐
   │ Redis Cluster (counters)                    │
   │  shard 1 ─ replica   shard 2 ─ replica  ... │
   └─────────────────────────────────────────────┘

   ┌──────────────┐  push / poll   ┌──────────────────────┐
   │ Rules service│ ─────────────► │ every gateway's      │
   │ + Postgres   │                │ in-memory rules cache│
   └──────▲───────┘                └──────────────────────┘
          │ admin UI / API
   ┌──────┴───────┐
   │  Operators   │
   └──────────────┘

   Gateways ──► metrics (allowed / denied / shadow-denied / fail-open) ──► dashboards & alerts
```

The limiter lives in the [API gateway](../../../basics/06-building-blocks/02-reverse-proxy-and-api-gateway.md) because that's where the client is identified (API key / user from the auth step) and before any expensive backend work. Gateways stay [stateless](../../../basics/02-client-server-and-apis/03-stateless-vs-stateful.md); all counter state is in Redis.

### Flow 1 — a request is checked

1. Request arrives at any gateway via the [load balancer](../../../basics/06-building-blocks/01-load-balancer.md). Auth runs first, so the gateway knows the API key and plan.
2. Middleware looks up matching rules in its **in-memory rules cache** (no network).
3. **Deny cache check:** if this key was rejected moments ago with "blocked until T", reject immediately without touching Redis.
4. Build counter keys, run **one Lua script** on the right Redis shard. The script refills/decrements atomically and returns `allowed, remaining, reset_at` for each rule.
5. Any rule says no → return `429` with headers; if blocked for > ~1 s, store "blocked until T" in the deny cache.
6. All rules say yes → forward to the backend, add `X-RateLimit-*` headers to the response.
7. Emit metrics (counter increments, batched) — never synchronously.

### Flow 2 — a rule changes

1. Operator updates a rule via the admin API → validated and written to Postgres with a new `version`.
2. Rules service publishes "rules changed, version 812" (Redis pub/sub, a message bus, or gateways poll every ~10 s).
3. Each gateway pulls the full rule set, swaps it in atomically.
4. New rules start in `shadow` mode; once the dashboards show the expected deny rate, flip to `enforce`.

If the rules service is down, gateways **keep using their last-known rules** — the service is not on the request path.

---

## Deep dives

### 1. Where the check runs

| Option | How | Pros | Cons |
|---|---|---|---|
| **Library/middleware in the gateway** | Gateway talks to Redis directly | Fewest hops (one Redis call); no extra service to run | Every gateway language/stack needs the library |
| **Central rate-limit service** | Gateway calls an RPC service, which talks to Redis (Envoy's global rate limit service follows this model) | One implementation, language-agnostic, easy to evolve | Extra network hop; another fleet to scale and keep up |
| **Sidecar per service** | Limiter proxy next to each service | Per-service rules; works in a service mesh | More moving parts; mostly for service-to-service limits |
| **Edge (CDN/WAF)** | Provider rules | Stops floods before they reach you | Coarse — only knows IP/path, not the user's plan |

**Recommendation:** **layered.** Coarse per-IP limits at the edge to absorb floods; the main per-user/per-API-key limits as **gateway middleware calling Redis directly**. Move to a central service only when many different gateways/languages need the same logic.

### 2. Accuracy vs latency — how often to talk to Redis

| Strategy | Accuracy | Latency / load | Notes |
|---|---|---|---|
| **Redis on every request** | Near-exact | +1 round trip per request | Default; ~0.5 ms in-zone |
| **Local counters, sync periodically** (every ~100 ms) | Can overshoot by up to (gateways × requests per sync interval) | Almost zero added latency | Good for huge, coarse limits (e.g. 1M/min per tenant) |
| **Local token leases** | Gateway grabs a batch of e.g. 50 tokens from Redis, spends locally | 1 Redis call per batch | Overshoot bounded by unused leased tokens |
| **Local-only (per node)** | ❌ Limit × number of gateways | Zero | Only as an emergency fallback |

**Recommendation:** Redis on every request for normal limits. For a handful of very high-volume keys (a big tenant doing 50k req/s), use **token leases** so one key doesn't create one hot Redis shard ([hot keys](../../../advanced/07-multi-region-and-scale/04-hot-keys-and-hot-partitions.md)). This is a [consistency](../../../basics/05-distributed-systems-theory/02-consistency-models.md) trade: a slightly fuzzy count in exchange for speed.

### 3. Correctness under concurrency and clock skew

- **Race conditions:** two gateways read "99", both allow. Fix: do read-modify-write **inside one Lua script** — Redis runs scripts atomically. (Details in the [rate limiter note](../../../basics/06-building-blocks/07-rate-limiter.md).)
- **Multiple rules, one round trip:** keys for one client share a hash tag, so a single script checks all of them. Rules keyed on something else (IP, global route limit) go to other shards — pipeline those calls in parallel.
- **Clock skew:** token bucket refill depends on "now". If each gateway passes its own clock, a gateway running 2 s fast hands out extra tokens. Fix: use **Redis's own clock** (`TIME`) inside the script, so one shard is the single time source for its keys ([time & clocks](../../../advanced/01-consensus-and-coordination/06-time-and-clocks.md)).
- **Partial deductions:** if rule A allows and rule B rejects, don't charge rule A. The script checks all rules first, then deducts only if all pass.

### 4. Failure modes — fail open or fail closed?

Redis being slow or down is the most important failure. The limiter must not take the API down with it ([single point of failure](../../../basics/03-core-scalability-concepts/04-single-point-of-failure.md)).

| Policy | Behaviour when Redis is unavailable | Good for | Risk |
|---|---|---|---|
| **Fail open** | Allow all requests | General API traffic | No protection during the outage — abusers get through |
| **Fail closed** | Reject all requests | Login, OTP/SMS sending, password reset, paid third-party calls | Your own outage becomes a total outage for that endpoint |
| **Fail to local limit** | Each gateway enforces `limit ÷ number_of_gateways` in memory | Most endpoints | Uneven LB spread means some clients get slightly more/less |

**Recommendation:** per-rule `on_store_failure`, defaulting to **fail open with a local fallback limiter**. Security- and cost-sensitive rules **fail closed**.

Mechanics that make this work:

- **Strict timeout** on the Redis call (~5 ms) — a slow limiter is as bad as a dead one.
- **[Circuit breaker](../../../advanced/05-microservices-patterns/03-circuit-breaker-and-bulkhead.md)** around Redis: after repeated timeouts, stop calling it for a few seconds and use the fallback, instead of making every request wait for a timeout.
- **Replicas + automatic failover** per shard. On failover a few seconds of counts may be lost (async replication) — clients get a slightly generous window, which is acceptable.
- The rules service and Postgres can be down for hours without affecting requests (cached rules).

### 5. Multi-region

A client with a "1,000 req/min" limit may be routed to both `us-east` and `eu-west`.

| Approach | How | Pros | Cons |
|---|---|---|---|
| **Independent per-region limits** | Each region enforces the full limit | Simple, fast | Client can get N regions × limit |
| **Split the quota** | Each region gets a share (e.g. by its traffic share), rebalanced every few seconds/minutes | Local latency, bounded total | Slight unfairness if a client's traffic shifts region |
| **Single global Redis** | All regions call one region's Redis | Exact | Cross-region round trip (tens to 100+ ms) on every request ❌ |
| **Local count + async sync** | Each region counts locally and replicates increments to others (CRDT-style counters) | Low latency, converges to the global count | Overshoot during replication lag |

**Recommendation:** enforce **in-region** (Redis cluster per region) with **async sync of counts** or a periodically rebalanced quota split. Most clients are pinned to one region by DNS/geo routing anyway, so overshoot is small. Only for rare, expensive actions (e.g. "5 SMS per hour") pay the cross-region cost of a strongly consistent global counter. See [geo-replication](../../../advanced/07-multi-region-and-scale/01-geo-replication.md).

---

## Scaling, bottlenecks & failures

| What breaks first | Why | Fix |
|---|---|---|
| **Redis ops/s** | Every request = 1+ Redis ops | Add shards ([horizontal scaling](../../../basics/03-core-scalability-concepts/01-vertical-vs-horizontal-scaling.md)); batch rules per client into one script |
| **Hot counter key** | One attacker or one huge tenant hits one shard | Deny cache at gateways (blocked clients cost zero Redis calls), token leases for big tenants |
| **Added latency** | Redis in another zone, or network blips | Redis in the same zone as gateways, connection pooling, pipelining, strict timeout |
| **Redis shard failure** | Primary crashes | Replica failover; fallback policy during the gap |
| **Bad rule pushed** | Typo sets limit to 10 instead of 10,000 | Shadow mode first, validation, versioned rules with one-click rollback |
| **Retry storms** | Rejected clients retry instantly, multiplying load | `Retry-After` header, documented exponential backoff; edge limits catch the worst |
| **Overall overload** | Total traffic exceeds backend capacity even if every client is within its limit | Per-client limits aren't enough — add global per-endpoint limits and [load shedding](../../../advanced/06-reliability-and-observability/03-graceful-degradation-and-load-shedding.md) |

### Monitoring

| Metric | Why |
|---|---|
| Allowed vs rejected per rule (rate and %) | Spot attacks, and spot rules that are too tight |
| Shadow-mode would-be rejections | Validate a new rule before enforcing |
| Redis p50/p99 latency, errors, CPU per shard | The limiter's own health; find hot shards |
| Fail-open / fallback events | You're running unprotected — page someone |
| Top-N throttled keys | Find abusers or customers who need a higher plan |

Alert on a **sudden jump in 429 rate** (bad rule or attack) and on **any sustained fail-open**.

---

## Trade-offs summary

| Decision | Chosen | Gave up |
|---|---|---|
| Placement | Gateway middleware + coarse edge limits | One central implementation for every stack |
| Counter store | Redis Cluster, Lua scripts | Perfect durability of counts (a failover may reset some) |
| Accuracy | Near-exact via Redis per request; leases for huge keys | Exactness for the biggest tenants |
| Time source | Redis server clock | Nothing much — avoids gateway clock skew |
| Failure policy | Fail open + local fallback; fail closed for sensitive rules | Protection during Redis outages (for fail-open rules) |
| Multi-region | Regional enforcement + async sync | Strict global limits (small overshoot possible) |
| Rule delivery | Cached in gateways, pushed/polled | Instant propagation (a few seconds' delay) |

---

## Interview checklist

- Start with **who is limited (key) and by what rules**; show a rule config example.
- Explain why **local per-server counters fail** behind a load balancer → shared Redis.
- Pick an algorithm in one line (token bucket or sliding window counter) and **link to the details** rather than spending the interview on it.
- Place the limiter: **edge for floods, gateway for per-user limits**.
- Size Redis by **ops/s, not memory**.
- Atomicity with **Lua scripts**, hash tags for multi-rule checks, **Redis clock** to avoid skew.
- **Fail open vs fail closed**, per rule; strict timeouts + circuit breaker + local fallback.
- Rules service **off the hot path**, with shadow mode and rollback.
- **Multi-region**: regional enforcement, explain the overshoot trade-off.
- Return **429 + Retry-After + X-RateLimit-* headers**; mention monitoring and alerts.
