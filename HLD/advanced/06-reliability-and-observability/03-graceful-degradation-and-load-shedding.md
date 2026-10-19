# Graceful Degradation & Load Shedding

## Brief

**Graceful degradation means that when part of a system breaks or gets overloaded, you turn off the less important features so the important ones keep working, instead of letting everything fail together.**

**Load shedding** is the overload half of that idea: when more requests arrive than you can handle, you deliberately **reject some of them quickly** (starting with the least important) so the rest still get fast, correct answers.

Both rest on one uncomfortable truth: under enough load *something* will fail. The only question is whether you choose what fails, or the system chooses for you — usually by failing everything at once.

---

## The problem it solves: overload kills everyone, not just the extra requests

A service can handle 1,000 req/s. A flash sale sends 1,500 req/s.

```
WITHOUT load shedding

 incoming 1,500/s ──► [ queue grows forever ] ──► server works on 1,000/s
                                                    │
     every request now waits in line ──► latency 200 ms → 2 s → 20 s
     clients time out at 3 s ──► server is still doing work for requests
                                  nobody is waiting for anymore
     clients retry ──► incoming becomes 3,000/s ──► 💥

 Goodput (useful responses): ~0 req/s ❌


WITH load shedding

 incoming 1,500/s ──► admission check ──► accept 1,000/s ──► fast responses ✅
                            │
                            └──► reject 500/s instantly with 503 + Retry-After

 Goodput: ~1,000 req/s ✅
```

An overloaded server that accepts everything ends up serving **nobody** well. One that says "no" quickly to some still serves most users well.

---

## The analogy that makes it click

**A restaurant on a packed Saturday night.**

- **Load shedding:** the host at the door says "sorry, 45-minute wait" or "we're full" instead of seating 200 people in a room built for 80. The 80 seated people still get decent service.
- **Priority:** people with reservations get seated first; walk-ins get turned away first.
- **Graceful degradation:** the kitchen is swamped, so they pause the 12-step tasting menu and only serve the simple dishes. You still eat — just not the fancy stuff.
- **Kill switch:** the dessert station's oven breaks, so the manager crosses desserts off the menu. Mains are unaffected.

The bad restaurant seats everyone, the kitchen melts down, and *every* table waits 2 hours.

---

## The vocabulary

| Term | Meaning |
|---|---|
| **Graceful degradation** | Serving a reduced but still useful experience when parts fail. |
| **Fallback** | The alternative answer used when the normal path fails (cached data, default value). |
| **Load shedding** | Rejecting excess requests early and cheaply to protect the system. |
| **Admission control** | The check at the entrance that decides "accept or reject" for each request. |
| **Goodput** | Requests per second that succeed *in time* to be useful. Throughput minus wasted work. |
| **Criticality / priority** | How important a request is (checkout > recommendations > analytics). |
| **Kill switch** | A flag that instantly turns off a feature in production. |
| **Retry budget** | A cap on retries as a fraction of normal traffic. |

---

## Graceful degradation

### Core vs optional features

Split every page or API into **must-have** and **nice-to-have**.

```
Amazon-style product page:

┌──────────────────────────────────────────────────────┐
│  Product title, price, image, [Add to cart]  ◄── CORE: must work
├──────────────────────────────────────────────────────┤
│  "Customers also bought..."                  ◄── optional (recommendation svc)
│  Reviews (4.5★, 2,301 ratings)               ◄── optional (reviews svc)
│  "Only 3 left — delivery by Tuesday"         ◄── optional (inventory estimate)
└──────────────────────────────────────────────────────┘

Recommendation service is down?
  ❌ Bad:  whole page returns 500
  ✅ Good: page renders without the "also bought" box
```

### Common fallbacks

| Failure | Fallback |
|---|---|
| Recommendation service down | Show a static "bestsellers" list |
| Personalization slow | Show the non-personalized version |
| Database read replica overloaded | Serve [cached](../../basics/06-building-blocks/03-caching.md) data, even if a bit stale |
| Search cluster unhealthy | Simpler search (prefix match only), or hide filters |
| Image resizing service down | Serve the original image |
| Write path down | Accept writes into a [queue](../../basics/06-building-blocks/05-message-queues.md) and process later ("your order is being confirmed") |
| Everything down | Static "we'll be back" page from the [CDN](../../basics/06-building-blocks/04-cdn.md) |

**How to wire it:** every call to an optional dependency gets a **short timeout**, and on failure returns the fallback instead of an exception. Pair it with a [circuit breaker](../05-microservices-patterns/03-circuit-breaker-and-bulkhead.md) so you stop calling a dependency that's clearly dead, and with **bulkheads** so a slow optional dependency can't use up all your threads.

### Feature flags and kill switches

A **feature flag** is a runtime config value checked in code. A **kill switch** is a flag used to turn something *off* in an emergency, without a deploy.

```python
if flags.is_enabled("recommendations_widget"):
    recs = fetch_recommendations(user, timeout=0.15)
else:
    recs = []          # degraded: page just skips the widget
```

```
Incident at 9:02 PM: recommendation svc is melting the shared DB

   Without kill switch: write fix → review → build → deploy  ≈ 30+ min ❌
   With kill switch:    flip flag in dashboard                ≈ 10 sec ✅
```

Many large systems also have **pre-planned degradation levels**, decided calmly in advance:

| Level | What's turned off |
|---|---|
| 0 — normal | Nothing |
| 1 — elevated | Recommendations, "trending" widgets, non-critical background jobs |
| 2 — high | Search filters, personalization, analytics events |
| 3 — critical | Everything except login, browse, checkout |

---

## Load shedding

### Shed early and cheap

Rejecting must cost far less than serving, or the rejecting itself overloads you.

```
Request ──► [LB / gateway] ──► [service front door] ──► [business logic + DB]
              ▲ cheapest          ▲ still cheap            ▲ expensive
              shed here           or here                  NOT here
```

Return `503 Service Unavailable` (or `429` for per-client limits) with a `Retry-After` header, so well-behaved clients back off.

### Shedding by priority

Not all requests are equal. Tag each request with a priority at the edge and shed the lowest first.

```
Load:  ▁▂▃▅▆▇██████▇▅▃▂▁
                 │
  Capacity ──────┼──────────────────────────
                 ▼
  Shedding order as load climbs:
   1. ❌ Background / batch (analytics, prefetch, crawler traffic)
   2. ❌ Non-critical user features (recommendations, "who viewed")
   3. ❌ Retries (they're already a second attempt)
   4. ✅ Critical user actions (login, checkout, payment) — shed last
```

Real examples:

- **Google** tags RPCs with a **criticality** (`CRITICAL_PLUS`, `CRITICAL`, `SHEDDABLE_PLUS`, `SHEDDABLE`) that propagates downstream, so a backend knows what to drop first (described in the Google SRE book, "Handling Overload").
- **Netflix** added priority-based shedding at its API gateway (Zuul): when overloaded, it drops prefetch/background requests before ones that start playback.

### Admission control: how to decide "too much"

| Method | How it works | Notes |
|---|---|---|
| **Fixed concurrency limit** | Max N in-flight requests; reject the N+1th | Simple; N must be tuned |
| **Queue length limit** | Reject if waiting queue > K | Prevents unbounded queues |
| **CPU / utilization threshold** | Reject low priority when CPU > 80%, more at 90% | Easy, but CPU isn't always the bottleneck |
| **Adaptive concurrency** | Measure latency; if it rises, lower the limit (like TCP congestion control) | Self-tuning. Netflix's open-source `concurrency-limits` library does this |
| **Rate limiting** | Cap requests per client per second | Protects against one noisy client, not total overload — see [rate limiter](../../basics/06-building-blocks/07-rate-limiter.md) |

### Queue timeouts: don't do dead work

A request that waited 5 s in a queue, for a client that gave up at 3 s, is **pure waste** if you process it.

```
t=0s    request arrives, joins queue
t=3s    client times out and leaves   ◄── nobody is waiting anymore
t=5s    worker picks it up
        ❌ naive: process it anyway (wastes capacity during overload)
        ✅ smart: check deadline → expired → drop it immediately
```

Techniques:

- **Propagate deadlines** (e.g. gRPC deadlines) so every hop knows how much time is left — see [deadline propagation](../../basics/05-distributed-systems-theory/04-idempotency-retries-timeouts.md#deadline-propagation).
- **Max time-in-queue**: drop anything that waited longer than X.
- **CoDel + adaptive LIFO** (described in Facebook's "Fail at Scale" paper): when the queue is backed up, serve the *newest* requests first (their clients are still waiting) and drop requests that sat too long.

---

## Retry storms and retry budgets

Overload + retries is the classic way a small slowdown becomes a full outage (see [retry storms](../../basics/05-distributed-systems-theory/04-idempotency-retries-timeouts.md#retry-storms) for the multiplication effect).

```
The metastable failure loop:

  service slow ──► clients time out ──► clients retry ──► more load
       ▲                                                     │
       └─────────────────────────────────────────────────────┘

  The original trigger (a short spike) is gone, but the system stays down,
  because retries alone keep it overloaded.
```

**Retry budget:** instead of "retry each failed request up to 3 times", cap retries as a **ratio of normal traffic**.

```
Rule: retries may be at most 10% of successful requests.

Healthy:   1,000 req/s, 5 failures/s   → retry all 5        ✅ (0.5%)
Overloaded: 1,000 req/s, 600 failing   → retry only ~100/s  ✅ (capped at 10%)
                                          without a budget: 600 × 3 = 1,800 extra req/s ❌
```

| Defense | What it does |
|---|---|
| **Retry budget / token bucket** | Each success adds a fraction of a token; each retry spends one. No tokens, no retry. (gRPC retry throttling, Finagle, Envoy and the AWS SDKs use variations of this.) |
| **Exponential backoff + jitter** | Spread retries out over time. |
| **Retry at one layer only** | Avoid 3 × 3 × 3 = 27× amplification. |
| **Don't retry on 503 shed responses** (or honor `Retry-After`) | A shed means "I'm overloaded" — retrying immediately makes it worse. |
| **Circuit breaker** | Stop calling entirely for a while. |

---

## Putting it together: layers of defense

```
 Client          Edge / Gateway          Service                    Dependencies
 ───────         ──────────────          ───────                    ────────────
 backoff +       rate limit per          admission control          timeouts
 jitter          client                  (concurrency limit)        circuit breaker
 retry budget    priority tagging        priority shedding          bulkhead
 honor           global shed when        queue deadline check       fallback value
 Retry-After     backends report         kill switches for          
                 overload                optional features          
```

Related: [backpressure](../04-event-driven-architecture/05-backpressure.md) (the same idea for streams and queues — slow the producer down instead of dropping), [hot keys](../07-multi-region-and-scale/04-hot-keys-and-hot-partitions.md) (overload on just one shard).

---

## Where it's used

| System | How it uses degradation / shedding |
|---|---|
| **Google** | Criticality tags on RPCs, client-side adaptive throttling, per-customer quotas (SRE book). |
| **Netflix** | Hystrix-era fallbacks (e.g. non-personalized rows if personalization fails), priority shedding at Zuul, adaptive concurrency limits. |
| **Amazon** | Product pages render without failed optional widgets; the Builders' Library documents load shedding to protect goodput. |
| **Facebook / Meta** | CoDel and adaptive LIFO queues for overloaded services ("Fail at Scale"). |
| **Envoy / service meshes** | Built-in circuit breakers, retry budgets, adaptive concurrency and admission-control filters — see [service mesh](../05-microservices-patterns/04-service-mesh.md). |

---

## Gotchas

- **Fallbacks that are never tested don't work.** The fallback code path runs rarely, so it rots. Test it with [chaos experiments](04-chaos-engineering.md).
- **Fallback that hits the same broken thing.** "If the DB fails, read from the DB replica" doesn't help if the replica is what's overloaded.
- **Stale data can be wrong data.** A cached price is fine for browsing, not for charging the card.
- **Shedding too late.** If you only reject after parsing, auth, and a DB call, rejecting is as expensive as serving.
- **Health checks that fail under load** make the load balancer pull "unhealthy" servers out, pushing *more* load onto the rest — a cascade. Keep liveness checks cheap and separate from overload.
- **Autoscaling is too slow** for a sudden spike (minutes to add capacity). Shedding protects you in the meantime.
- **Silent degradation.** Users and on-call should know. Emit metrics for every fallback and shed request.

---

## Trade-offs

| Approach | ✅ Gains | ❌ Costs |
|---|---|---|
| Graceful degradation | Core features stay up | More code paths; partial experience; must decide priorities ahead of time |
| Load shedding | Protects goodput and latency for accepted requests | Some users get errors on purpose |
| Kill switches | Seconds to mitigate | Flag sprawl; old flags must be cleaned up |
| Retry budgets | Prevents retry storms | Some recoverable failures aren't retried |
| Queue deadlines | No wasted work | Needs deadline info passed through every hop |
