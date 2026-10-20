# URL Shortener — Architecture

## Brief

**A URL shortener turns a long URL into a short code, and redirects anyone who opens the short link back to the original.**

`https://example.com/blog/2026/10/how-we-scaled-our-checkout-flow?utm_source=x` becomes `https://sho.rt/aZ3k9Qx`. Creating links is rare; clicking them is constant. So this is a **read-heavy key-value lookup** that has to be fast, always up, and never hand out the same code twice.

---

## The analogy that makes it click

**A URL shortener is a coat check.**

You hand over a big coat (the long URL) and get a small numbered ticket (the short code). Later, anyone holding that ticket can walk up and get the coat back instantly.

- The attendant must **never give two people the same ticket number** → unique code generation.
- Finding a coat by ticket number must be **instant** → indexed key lookup + cache.
- The most popular coats are kept **right by the counter**, not in the back room → caching hot links.
- If the coat room burns down, every ticket in circulation is worthless → durability and replication matter.

---

## Requirements

### Functional

| # | Requirement |
|---|---|
| F1 | Given a long URL, return a short URL (`POST /shorten`) |
| F2 | Opening a short URL redirects to the long URL |
| F3 | Optional custom alias (`sho.rt/my-launch`) |
| F4 | Optional expiry time per link |
| F5 | Basic click analytics (count, referrer, country) — not on the redirect's critical path |

Out of scope: user accounts UI, link editing, QR codes.

### Non-functional

| Requirement | Target |
|---|---|
| **Low redirect latency** | p99 well under 100 ms end to end; the server side should be a few ms |
| **High availability** | A dead short link breaks everywhere it was shared — aim for 99.99% on redirects |
| **Durability** | Once created, a mapping must not be lost |
| **Uniqueness** | Two long URLs must never get the same code |
| **Unpredictability** (nice to have) | Codes shouldn't be trivially enumerable |
| **Read-heavy** | Assume ~100 reads per write |

---

## Back-of-the-envelope estimation

All numbers are **assumptions for the interview**, not real-company figures.

**Traffic**

```
New URLs:        100 M / day
Write QPS:       100 M / 86,400 s     ≈ 1,160 /s     (peak ~3x  ≈ 3,500 /s)
Read:write       100 : 1
Read QPS:        1,160 × 100          ≈ 116,000 /s   (peak ≈ 350,000 /s)
```

**Storage** (keep links for 10 years)

```
Total URLs:      100 M × 365 × 10     ≈ 365 B records
Per record:      ~500 bytes (code, long URL, owner, timestamps)
Raw storage:     365 B × 500 B        ≈ 180 TB
With 3x replication                   ≈ 550 TB
```

**Code length** (base62 = `a-z A-Z 0-9`)

```
62^6 ≈ 56.8 billion     < 365 B   ❌ not enough
62^7 ≈ 3.5 trillion     > 365 B   ✅ 7 characters is plenty
```

**Bandwidth**

```
Writes in:   1,160 /s × 500 B    ≈ 0.6 MB/s
Reads out:   116,000 /s × 500 B  ≈ 58 MB/s   (redirect responses are tiny)
```

**Cache** (80/20 rule: ~20% of links get ~80% of clicks)

```
Daily reads:          ~10 B
Cache 20% of that:    10 B × 0.2 × 500 B  ≈ 1 TB   (upper bound —
                      many of those reads are repeats of the same URL,
                      so the real hot set is much smaller)
```

**Takeaway:** writes are easy (~1k/s). The real job is serving **~100k+ lookups/s** with low latency — a caching problem.

---

## API design

REST over HTTPS ([API styles](../../../basics/02-client-server-and-apis/02-api-styles.md)).

### Create a short link

```http
POST /api/v1/urls
Authorization: Bearer <api-key>
Content-Type: application/json

{
  "long_url": "https://example.com/blog/2026/10/how-we-scaled-checkout",
  "custom_alias": "checkout-story",      // optional
  "expires_at": "2027-10-20T00:00:00Z"   // optional
}
```

```http
201 Created
{
  "code": "checkout-story",
  "short_url": "https://sho.rt/checkout-story",
  "long_url": "https://example.com/blog/2026/10/how-we-scaled-checkout",
  "expires_at": "2027-10-20T00:00:00Z"
}
```

Errors: `400` invalid URL, `409` alias already taken, `429` rate limited.

### Redirect

```http
GET /aZ3k9Qx

302 Found
Location: https://example.com/blog/2026/10/how-we-scaled-checkout
Cache-Control: private, max-age=0
```

`404` if the code doesn't exist, `410 Gone` if it has expired.

### Analytics (optional)

```http
GET /api/v1/urls/aZ3k9Qx/stats?from=2026-10-01&to=2026-10-20
→ { "clicks": 18234, "by_country": {"IN": 9120, "US": 4011, ...} }
```

---

## Data model

### `urls` (the core mapping)

| Column | Type | Notes |
|---|---|---|
| `code` | string (7–30 chars) | **Primary key / partition key** |
| `long_url` | string (up to ~2 KB) | |
| `owner_id` | string | Nullable for anonymous links |
| `created_at` | timestamp | |
| `expires_at` | timestamp | Nullable |

Optional secondary table `urls_by_owner(owner_id, created_at, code)` to list a user's links.

### `click_events` (analytics)

`(code, ts, country, referrer, user_agent_family)` — append-only, written asynchronously, stored in a columnar store ([row vs columnar](../../../advanced/03-storage-internals/04-row-vs-columnar-storage.md)).

### Which store?

The access pattern is a pure **get by key / put if absent**. No joins, no transactions across rows ([SQL vs NoSQL](../../../basics/04-databases/01-sql-vs-nosql.md)).

| Option | Fit |
|---|---|
| **Key-value / wide-column NoSQL** (DynamoDB, Cassandra) | ✅ Natural fit: partition by `code`, scales horizontally, built-in TTL |
| **Sharded SQL** (Postgres/MySQL) | ✅ Also fine: primary key index on `code`, shard by hash of `code`. More ops work at 180 TB. |
| **Single SQL instance** | ❌ Not at 180 TB, but fine for a first version |

**Pick:** a key-value store partitioned by `code` ([sharding](../../../basics/04-databases/05-sharding-and-partitioning.md)). Lookups hit the primary-key [index](../../../basics/04-databases/02-indexing.md), so each read is one partition, one key.

---

## High-level architecture

```
                         ┌─────────────┐
   User / browser ─────► │     DNS     │  sho.rt → nearest edge / LB
                         └──────┬──────┘
                                ▼
                     ┌─────────────────────┐
                     │  CDN / edge (opt.)  │  can cache popular redirects
                     └──────────┬──────────┘
                                ▼
                     ┌─────────────────────┐
                     │   Load balancer     │
                     └──────────┬──────────┘
              ┌─────────────────┼─────────────────┐
              ▼                 ▼                 ▼
      ┌──────────────┐  ┌──────────────┐  ┌──────────────┐
      │ App server 1 │  │ App server 2 │  │ App server N │   stateless
      │ + rate limit │  │ + local LRU  │  │              │
      │ + ID block   │  │              │  │              │
      └──┬───┬───┬───┘  └──────┬───────┘  └──────┬───────┘
         │   │   │             │                 │
         │   │   └────────┬────┴─────────────────┘
         │   │            ▼
         │   │   ┌──────────────────┐        ┌───────────────────┐
         │   │   │  Redis cluster   │        │  ID range service │
         │   │   │  code → long_url │        │  (hands out blocks│
         │   │   └────────┬─────────┘        │   of counter IDs) │
         │   │      miss  ▼                  └───────────────────┘
         │   │   ┌──────────────────────────────┐        ▲
         │   │   │  URL store (KV, sharded by   │        │ on startup /
         │   │   │  code, replicated x3)        │        │ block exhausted
         │   │   └──────────────────────────────┘        │
         │   └───────────────────────────────────────────┘
         ▼
   ┌───────────┐     ┌──────────────────┐     ┌──────────────────┐
   │   Kafka   │ ──► │ Stream processor │ ──► │ Analytics store  │
   │  (clicks) │     │ (aggregate/min)  │     │ (columnar)       │
   └───────────┘     └──────────────────┘     └──────────────────┘
```

The app tier is stateless, so it scales by adding servers behind the [load balancer](../../../basics/06-building-blocks/01-load-balancer.md) ([horizontal scaling](../../../basics/03-core-scalability-concepts/01-vertical-vs-horizontal-scaling.md)).

### Write path — `POST /api/v1/urls`

1. Request passes the LB; the app server checks the caller's [rate limit](../../../basics/06-building-blocks/07-rate-limiter.md) (spam is the main abuse vector).
2. Validate the URL (scheme is http/https, length cap, optional malware/phishing blocklist check).
3. **Custom alias?** Insert with a conditional "put if not exists" on `code = alias`. If it fails → `409`.
4. **No alias?** Take the next number from the server's local ID block (e.g. block `[5,000,000 – 5,999,999]`), encode it in base62 → `aZ3k9Qx`. If the block is used up, fetch a new one from the ID range service.
5. Write `code → long_url` to the URL store (replicated before acking — see [replication](../../../basics/04-databases/04-replication.md)).
6. Optionally write-through to Redis (new links are often clicked right after being shared).
7. Return `201` with the short URL.

### Read path — `GET /{code}`

1. DNS resolves `sho.rt` ([DNS](../../../basics/01-networking-fundamentals/04-dns.md)); request lands on the LB (or the CDN if edge caching is on).
2. App server checks its tiny local in-memory LRU (for the very hottest links).
3. Miss → check Redis ([caching](../../../basics/06-building-blocks/03-caching.md), cache-aside).
4. Miss → read the URL store by primary key, then populate Redis with a TTL.
5. If not found → `404` (and briefly cache the "not found" to stop repeated misses). If expired → `410`.
6. Return `302` with `Location: long_url` ([HTTP](../../../basics/01-networking-fundamentals/03-http-https.md)).
7. Fire-and-forget a click event to Kafka ([message queues](../../../basics/06-building-blocks/05-message-queues.md)). The redirect never waits for analytics.

---

## Deep dives

### 1. Generating the short code

The heart of the problem: unique, short, fast, and ideally not guessable.

| Approach | How | Pros | Cons |
|---|---|---|---|
| **Hash + truncate** | `base62(md5(long_url))[:7]` | Same URL → same code (dedup for free) | Collisions are inevitable at 365 B links; must check DB and retry with a salt |
| **Global counter + base62** | One DB sequence; `base62(next_id)` | Never collides, shortest codes | Counter is a [single point of failure](../../../basics/03-core-scalability-concepts/04-single-point-of-failure.md) and a bottleneck; codes are sequential (enumerable) |
| **Counter ranges (blocks)** | Each app server leases a block of 1 M IDs from a coordinator, then counts locally | No collisions, no per-request coordination | Crashed server wastes the rest of its block (fine — the space is huge) |
| **Pre-generated key service (KGS)** | Offline job fills a table with unused random codes; servers pop batches | Random-looking codes, no collisions | Extra service + storage; must mark keys used atomically |
| **Random + check** | Random 7-char code, `put if not exists`, retry on conflict | Simple, unguessable | Retry rate grows as the space fills; extra write round trip |

**Recommendation:** **counter ranges + base62**. Writes are only ~1k/s, so one coordinator handing out blocks is barely loaded. If enumeration is a concern, run the counter through a reversible bit-shuffle (or a small block cipher) before base62-encoding — still unique, no longer sequential-looking. The [Unique ID Generator](../03-unique-id-generator/architecture.md) design covers these schemes in depth.

### 2. 301 vs 302 redirect

| | **301 Moved Permanently** | **302 Found** (or 307) |
|---|---|---|
| Browser caches it? | ✅ Yes — later clicks may never reach you | ❌ No — every click hits your servers |
| Server load | Lower | Higher |
| Analytics | ❌ Undercounted | ✅ Every click seen |
| Can change/expire link later | Hard — browsers remember | Easy |

**Recommendation:** **302** if analytics or expiry matter (they usually do). Use 301 only when the product is "pure redirect, no stats" and you want to shed load.

### 3. Serving 100k+ redirects/s — caching layers

```
 browser ─► CDN edge ─► app local LRU ─► Redis ─► URL store
  (301)     (opt.)        (~µs)          (<1 ms)   (few ms)
```

| Layer | Hit cost | Use it for |
|---|---|---|
| Local LRU per app server | Microseconds, no network | Top few thousand viral links |
| Redis cluster | Sub-ms network hop | The bulk of the hot set |
| CDN edge ([CDN](../../../basics/06-building-blocks/04-cdn.md)) | Served near the user | Global low latency; but every edge hit is an uncounted click unless the CDN logs it |

- Shard Redis and the URL store with [consistent hashing](../../../basics/05-distributed-systems-theory/03-consistent-hashing.md) so adding a node moves only a slice of keys.
- Mappings are almost immutable, so **staleness is barely a problem** — the easy case for caching. Delete the key on expiry/takedown.
- A link going viral = a **hot key** on one Redis shard. The local LRU absorbs it; see [hot keys](../../../advanced/07-multi-region-and-scale/04-hot-keys-and-hot-partitions.md).

### 4. Custom aliases and duplicate long URLs

- **Alias uniqueness:** rely on the store's conditional write (`INSERT ... ON CONFLICT DO NOTHING` / DynamoDB condition expression). A [Bloom filter](../../../advanced/03-storage-internals/03-bloom-filters.md) of taken codes can answer "definitely free" instantly for the UI's "is it available?" check; "maybe taken" still goes to the DB.
- **Keep aliases and generated codes from colliding:** e.g. require aliases to be ≥ 8 chars or contain a `-`, while generated codes are exactly 7 base62 chars.
- **Same long URL submitted twice?** Usually just create a new code (different owners want separate stats). If dedup is required, keep a `hash(long_url) → code` index per owner.

### 5. Click analytics without slowing redirects

- Redirect handler publishes `{code, ts, ip→country, referrer}` to Kafka and returns immediately.
- A [stream processor](../../../advanced/04-event-driven-architecture/04-stream-processing.md) aggregates per code per minute and writes to a columnar store.
- If Kafka is briefly down, buffer locally and drop on overflow — **losing a few clicks is acceptable; failing a redirect is not**.

---

## Scaling, bottlenecks & failures

| What breaks first | Why | Fix |
|---|---|---|
| **Database reads** | 100k+ lookups/s | Cache (aim for 95%+ hit ratio), read [replicas](../../../basics/04-databases/04-replication.md) |
| **Storage size** | ~180 TB over 10 years | Shard by `code`; expire and delete dead links |
| **One viral link** | Hot key on one shard | Local LRU, replicate the key across cache nodes |
| **Counter coordinator** | Single point of failure for new codes | Blocks are leased in advance (servers survive coordinator downtime for a while); run the coordinator replicated with leader election |
| **Spam / phishing creation** | Free anonymous links attract abuse | Rate limit `POST`, URL blocklists, CAPTCHA for anonymous users |
| **Region outage** | Redirects must always work | Replicate the read path to multiple regions ([geo-replication](../../../advanced/07-multi-region-and-scale/01-geo-replication.md)); writes can stay single-region |

**Failure behaviour:**

- **Redis down** → reads fall through to the DB. Survivable only if the DB can take the load briefly; protect it with request coalescing and connection limits.
- **A DB shard down** → its replica is promoted; links on that shard fail for seconds, the rest are unaffected.
- **Analytics pipeline down** → redirects unaffected; some click data lost or delayed.

The read path is what users feel, so it gets the most redundancy ([availability vs reliability](../../../basics/03-core-scalability-concepts/03-availability-vs-reliability.md)).

---

## Trade-offs summary

| Decision | Chosen | Gave up |
|---|---|---|
| Code generation | Counter ranges + base62 | Dedup of identical URLs; sequential-looking codes unless shuffled |
| Code length | 7 chars | Slightly longer than needed early on |
| Redirect type | 302 | More server load than 301 (browser won't cache) |
| Store | Key-value NoSQL, sharded by `code` | Ad-hoc queries and joins |
| Caching | Local LRU + Redis (+ optional CDN) | Some memory cost; small staleness window on deletes |
| Analytics | Async via Kafka | Exactly-once click counts |
| Consistency | Strong on create (alias uniqueness), cached reads | A deleted link may redirect for up to the cache TTL |

---

## Interview checklist

- Clarify scale and the **read:write ratio** (~100:1) up front.
- Do the math: **62^7 ≈ 3.5 T** codes justifies 7 characters.
- Compare code-generation schemes; explain why hashing collides and why a single counter is a SPOF; land on **counter ranges** or a KGS.
- Explain **301 vs 302** and its effect on analytics.
- Draw the **read path with cache layers**; mention hit ratio and hot keys.
- Choose a **key-value store partitioned by code** and justify it.
- Keep analytics **off the critical path** (queue + stream processing).
- Cover abuse: **rate limiting**, URL blocklists.
- Mention expiry (`410 Gone`), custom alias conflicts (`409`), and multi-region reads.
