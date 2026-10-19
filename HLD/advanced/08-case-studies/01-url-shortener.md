# Design: URL Shortener

## Brief

**We're building a service like bit.ly that turns a long URL into a short code and redirects anyone who visits the short link — the core challenge is generating unique short keys at scale and serving a flood of redirects with very low latency.**

On paper it's the "hello world" of system design: one table, two endpoints. In practice, interviewers use it to test whether you can reason about **key generation without collisions**, a **100:1 read-to-write ratio**, **caching**, and the choice between **301 and 302** redirects (which quietly decides whether you get analytics at all).

The design that falls out: a stateless redirect tier backed by a heavily cached key-value store, a separate key generation scheme that never needs a "does this exist?" check, and an asynchronous click-analytics pipeline that stays off the hot path.

---

## Requirements

### Functional

- Given a long URL, return a short URL like `https://sho.rt/aZ3kQ9x`.
- Visiting the short URL redirects to the original long URL.
- Optional **custom alias** (`sho.rt/my-launch`), if not already taken.
- Optional **expiry time**; expired links return `404`/`410`.
- **Click analytics**: total clicks, clicks over time, referrer, country, device.

### Non-functional

- **Very low redirect latency** — p99 under ~50 ms server-side. A redirect sits in front of every click.
- **High availability for redirects** (99.99%). A broken short link in a printed ad can't be fixed.
- **Read-heavy**: ~100 redirects per link created.
- Short codes should be **unpredictable** enough that people can't trivially enumerate all links.
- Analytics can be **eventually consistent** (a few seconds to minutes behind is fine).

### Out of scope

- User accounts, billing, link editing UI.
- Malware/phishing scanning (mention it, don't design it).
- QR code generation.

---

## Back-of-the-envelope estimates

Assumptions: **100M new links per month**, **100:1 read:write**, links kept for **5 years**, ~500 bytes per record.

```
Writes:   100M / month  ÷ (30 × 86,400 s)        ≈ 40 writes/s      (peak ~4x → ~160/s)
Reads:    40 × 100                               ≈ 4,000 redirects/s (peak ~16,000/s)

Total links over 5 years:  100M × 12 × 5         = 6 billion links
Storage:                   6B × 500 bytes        ≈ 3 TB  (+ replication ×3 → ~9 TB)

Cache (hot 20% of daily reads, 80/20 rule):
   daily reads = 4,000 × 86,400                  ≈ 350M/day
   20% of those are distinct hot links, ~500 B   ≈ 35 GB  → fits in a small Redis cluster

Bandwidth (redirect response ~500 B incl. headers):
   16,000/s × 500 B                              ≈ 8 MB/s  — tiny
```

| Short code length | Base62 combos | Enough for 6B links? |
|---|---|---|
| 6 chars | 62⁶ ≈ 56.8 billion | Yes, ~9x headroom |
| 7 chars | 62⁷ ≈ 3.5 trillion | Yes, very comfortable |

**Pick 7 characters.** It's one extra character for 60x more space, and it makes guessing valid codes much harder (6B used out of 3.5T means a random guess hits ~0.2% of the time).

---

## API design

```
POST /api/v1/urls
  body: { "long_url": "https://...", "custom_alias": "my-launch"?, "expires_at": "2027-01-01T00:00:00Z"? }
  201:  { "short_url": "https://sho.rt/aZ3kQ9x", "code": "aZ3kQ9x", "expires_at": ... }
  409:  alias already taken

GET /{code}
  302 Location: https://original.example.com/very/long/path
  404 if unknown, 410 if expired

GET /api/v1/urls/{code}/stats?from=...&to=...&granularity=day
  200: { "total_clicks": 1234, "series": [...], "top_referrers": [...], "countries": [...] }

DELETE /api/v1/urls/{code}       (owner only)
```

Rate-limit `POST` per API key/IP so nobody can burn through your keyspace or use you as a spam relay. See [Rate Limiter](../../basics/06-building-blocks/07-rate-limiter.md).

---

## Data model

```
urls
  code          VARCHAR(16)  PRIMARY KEY      -- "aZ3kQ9x" or custom alias
  long_url      TEXT
  owner_id      BIGINT       NULLABLE
  created_at    TIMESTAMP
  expires_at    TIMESTAMP    NULLABLE
  is_custom     BOOLEAN

click_events (append-only, in the analytics store)
  code, ts, ip_hash, country, referrer, user_agent_family, device

click_counts_by_day (rolled-up)
  (code, day) → count
```

**Which DB?** The access pattern is a pure key-value lookup by `code` — no joins, no range scans. That points to a **key-value / wide-column store** like **DynamoDB** or **Cassandra**: they scale horizontally by partitioning on `code` and give single-digit-ms reads. See [SQL vs NoSQL](../../basics/04-databases/01-sql-vs-nosql.md) and [Sharding](../../basics/04-databases/05-sharding-and-partitioning.md).

A sharded **PostgreSQL/MySQL** also works fine at 3 TB — and gives you a unique constraint for free, which is handy for custom aliases. Either is defensible; say *why*.

Analytics goes somewhere else entirely: a **columnar** store (ClickHouse, BigQuery, Druid) that is great at "count clicks grouped by day and country". See [Row vs Columnar Storage](../03-storage-internals/04-row-vs-columnar-storage.md).

---

## High-level design

```
                               ┌─────────────────┐
         create link           │   API Gateway   │   auth, rate limit
  Client ─────────────────────►│  / Load Balancer│
     │                         └───────┬─────────┘
     │ GET /aZ3kQ9x                    │
     │                     ┌───────────┴────────────┐
     ▼                     ▼                        ▼
┌──────────┐      ┌─────────────────┐      ┌─────────────────┐       ┌──────────────────┐
│   CDN /  │─────►│ Redirect Service│      │  Write Service  │──────►│  Key Generation  │
│  edge    │ miss │   (stateless)   │      │   (stateless)   │ batch │ Service (ranges) │
└──────────┘      └───┬─────────┬───┘      └────────┬────────┘       └────────┬─────────┘
                      │         │                   │                         │
                 1. get│    3. emit                 │ write                   │ claim range
                      ▼    click event              ▼                         ▼
               ┌────────────┐   │          ┌──────────────────┐        ┌──────────────┐
               │ Redis cache│   │          │  URL store (KV)  │        │ ZooKeeper /  │
               │ code→url   │   │          │ DynamoDB/Cassandra│       │ counter DB   │
               └─────┬──────┘   │          └──────────────────┘        └──────────────┘
              2. miss│          ▼                    ▲
                     └──────► (read) ────────────────┘
                         ┌──────────┐     ┌───────────────┐     ┌──────────────────┐
                         │  Kafka   │────►│ Stream workers│────►│ ClickHouse /     │
                         │ clicks   │     │ (enrich, agg) │     │ analytics store  │
                         └──────────┘     └───────────────┘     └──────────────────┘
```

**Create flow**

1. Client sends `POST /urls`. Gateway authenticates and rate-limits.
2. Write Service validates the URL (scheme, length, blocklist).
3. If there's a custom alias, it does a **conditional insert** (`INSERT ... IF NOT EXISTS` / DynamoDB `attribute_not_exists`). Conflict → `409`.
4. Otherwise it takes the next ID from its **locally held range** (see deep dive), base62-encodes it, and inserts the row. No collision check needed.
5. Returns the short URL.

**Redirect flow**

1. Browser hits `sho.rt/aZ3kQ9x`. DNS routes to the nearest edge; optionally the CDN serves a cached redirect.
2. Redirect Service looks up `code` in **Redis**. Hit (~95%+) → done in ~1 ms.
3. Miss → read from the URL store, populate Redis with a TTL, continue.
4. Check `expires_at`. Expired → `410`.
5. Return `302 Location: long_url`.
6. **Asynchronously** publish a click event to Kafka (fire-and-forget, buffered in-process). The user never waits on analytics.

---

## Deep dives

### 1. Generating short keys

Three classic approaches:

| Approach | How | Pros | Cons |
|---|---|---|---|
| **Hash the URL** | `base62(md5(long_url))[:7]` | Same URL → same code (free dedup) | **Collisions** — must check DB and retry with a salt; extra read on every write; predictable |
| **Counter + base62** | Global counter 1, 2, 3... → base62 | No collisions ever, simple | A single counter is a bottleneck/SPOF; sequential codes are **guessable** |
| **Pre-generated keys (KGS)** | Offline job generates random unique codes into a "free keys" table; servers grab batches | No collisions, random-looking, fast | Extra service + storage; keys handed to a crashed server are wasted |

**The practical answer: counter with ranges.** A coordination store (ZooKeeper, etcd, or a single DB row updated with `UPDATE ... SET next = next + 1000000 RETURNING`) hands each Write Service instance a **range** of a million IDs. The instance hands them out from memory. When a server crashes, its unused range is simply lost — with 3.5 trillion codes, nobody cares.

```
Coordinator:  next_range_start = 5,000,000

Server A claims [5,000,000 – 5,999,999]   → next = 6,000,000
Server B claims [6,000,000 – 6,999,999]   → next = 7,000,000

Server A: id 5,000,000 → base62 → "kPq2"  ... id 5,000,001 → "kPq3"
```

Base62 encoding is just "write the number in base 62" using `0-9a-zA-Z`:

```
alphabet = "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ"

encode(125):   125 % 62 = 1  → "1"     125 // 62 = 2
               2   % 62 = 2  → "2"     2   // 62 = 0  → stop
               read remainders in reverse → "21"     (2×62 + 1 = 125)
```

Pad to 7 characters if you want fixed-length codes.

To stop sequential codes being enumerable, **scramble** the ID before encoding: run it through a reversible bijection (e.g. a small Feistel cipher or multiply by a large odd number mod 62⁷). Still unique, but `aZ3kQ9x` and the next one look unrelated.

Hashing still has a niche: if you want the **same long URL to always return the same short code**, keep a secondary index `long_url_hash → code` and check it first.

### 2. 301 vs 302 redirects

| | **301 Moved Permanently** | **302 Found** (or 307) |
|---|---|---|
| Browser caches it? | Yes, often indefinitely | No (unless cache headers say so) |
| Load on our servers | Lower — repeat visits skip us | Every click hits us |
| Analytics | **Lose** repeat clicks | Every click is counted |
| Can we change/expire the target? | Not reliably — browsers remember | Yes |

Most commercial shorteners use **302** (or 301 with short `Cache-Control: max-age`) because analytics and expiry are the product. If the service is pure utility and load is the concern, 301 is fine. Say the trade-off out loud; that's what the interviewer is checking.

### 3. Caching a read-heavy workload

Reads outnumber writes 100:1, and link popularity follows a power law — a viral link can get millions of clicks in an hour. Use **cache-aside** with Redis in front of the KV store. See [Caching](../../basics/06-building-blocks/03-caching.md).

- **Eviction:** LRU. Hot links stay; dead links fall out.
- **TTL:** a few hours; cap it at `expires_at` so expired links don't linger in cache.
- **Invalidation:** URLs are effectively immutable, so invalidation only matters on delete/expiry — delete the cache key on those writes.
- **Negative caching:** cache "not found" for a short time so a bot scanning random codes doesn't hammer the DB.
- **Hot keys:** one viral code can overload a single Redis shard. Add a tiny **in-process LRU** (a few seconds TTL) on each Redirect Service instance, or replicate hot keys. See [Hot Keys](../07-multi-region-and-scale/04-hot-keys-and-hot-partitions.md).
- **Edge:** for 302s, you can still let the CDN cache the redirect for ~60 s if you count clicks from CDN logs instead. See [CDN](../../basics/06-building-blocks/04-cdn.md).

### 4. Analytics, custom aliases, and expiry

**Analytics.** Writing a counter row on every click would turn a read-heavy system into a write-heavy one. Instead, the Redirect Service pushes a click event to **Kafka** and returns immediately. Stream workers enrich (IP → country, user agent → device), pre-aggregate per minute, and write to ClickHouse. If Kafka is briefly unavailable, buffer locally and drop under extreme pressure — **losing a few clicks is better than slowing redirects**. See [Message Queues](../../basics/06-building-blocks/05-message-queues.md) and [Stream Processing](../04-event-driven-architecture/04-stream-processing.md).

**Custom aliases.** They share the `code` namespace with generated keys. Two rules prevent clashes:
- Require aliases to be a different shape (e.g. ≥ 8 chars or contain a `-`), or reserve them so the generator never produces them.
- Use a **conditional write** so two users racing for `my-launch` can't both win.

**Expiry.** Check `expires_at` on read (lazy expiry) so correctness never depends on a cleanup job. Then run a background sweeper (or the DB's native TTL — DynamoDB TTL, Cassandra `USING TTL`) to physically delete old rows. Do **not** recycle expired codes; someone may still have the old link printed.

---

## Bottlenecks and trade-offs

| Problem | Fix | Trade-off |
|---|---|---|
| Single global counter is a SPOF/bottleneck | Hand out ID ranges per server | Gaps in the ID space when servers crash (harmless) |
| Sequential codes are guessable | Scramble IDs with a bijection before base62 | Slightly more code; still deterministic |
| Hash-based codes collide | Check-and-retry, or avoid hashing | Extra DB read per write |
| Viral link overloads one cache shard | In-process cache + hot-key replication | Brief staleness after delete |
| Analytics writes overwhelm the DB | Async events → Kafka → columnar store | Stats lag by seconds/minutes; may drop a few events |
| 301 hides repeat clicks | Use 302 | More traffic to redirect tier |
| Region outage breaks all links | Replicate URL store to multiple regions; serve reads locally | Writes may lag across regions (fine — new links are rarely clicked in the first second elsewhere). See [Geo-Replication](../07-multi-region-and-scale/01-geo-replication.md) |
| Bots scanning random codes | Negative caching, rate limiting per IP | Some legit misses cached briefly |

---

## Interview tips

- **Lead with the numbers**: read:write ratio and total keys → 7 base62 chars. It justifies everything else.
- Interviewers probe **key generation** hardest. Compare hash vs counter vs KGS; land on ranges and explain why collisions are impossible.
- Always mention **301 vs 302** and its effect on analytics.
- Keep analytics **off the redirect path**. Synchronous counter writes are a common mistake.
- Common mistakes: forgetting custom alias races, ignoring expiry in the cache TTL, using `hash % N` for sharding (use [Consistent Hashing](../../basics/05-distributed-systems-theory/03-consistent-hashing.md) or the DB's native partitioning).
- Bonus points: abuse prevention (phishing scans, blocklists), and noting that the system is tiny in bandwidth but huge in request count.
