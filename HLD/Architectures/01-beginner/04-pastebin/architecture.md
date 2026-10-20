# Pastebin — Architecture

## Brief

**Pastebin lets a user paste a block of text, get back a short link, and share it; anyone with the link can read the text until it expires.**

It looks like a [URL shortener](../01-url-shortener/architecture.md) with a bigger payload, and the skeleton is the same: create → key → read by key. The differences are what make it interesting: the **content is large** (KBs to MBs, not a 100-byte URL), pastes **expire**, and **unlisted/private** pastes mean keys must be **unguessable**.

---

## The analogy that makes it click

**Pastebin is a coat check where the coats are bulky luggage.**

- The **ticket** (paste key) is small and lives in a quick-lookup ledger at the desk → **metadata DB**.
- The **luggage** itself goes to a big cheap warehouse out back → **object storage**.
- Very popular items are kept **by the front desk** → **cache / CDN**.
- Some luggage has a **"discard after 7 days" tag** → **expiry and cleanup**.
- For private luggage, the ticket number must be **random**, not "next number" — otherwise someone could just try ticket #1043 and walk off with another person's bag → **unguessable keys**.

---

## Requirements

### Functional

| # | Requirement |
|---|---|
| F1 | Create a paste (text + optional title, language for syntax highlighting) → get a unique URL |
| F2 | Read a paste by URL (rendered page and raw text) |
| F3 | Expiry: never, 10 min, 1 day, 1 week, ... or "burn after reading" |
| F4 | Visibility: **public** (listed), **unlisted** (anyone with link), **private** (owner only) |
| F5 | Optional: user accounts, list/delete my pastes, custom alias |

Out of scope: editing pastes, search over all pastes, comments.

### Non-functional

| Requirement | Target |
|---|---|
| **Read-heavy** | Assume ~10 reads per write |
| **Low read latency** | p99 < ~200 ms for a typical paste |
| **Durability** | A non-expired paste must not be lost |
| **Availability** | High, but a few minutes of create-path downtime is tolerable; reads matter more ([availability vs reliability](../../../basics/03-core-scalability-concepts/03-availability-vs-reliability.md)) |
| **Size limit** | Max 10 MB per paste (average ~10 KB) |
| **Unguessable keys** | Unlisted pastes must not be discoverable by enumeration |

---

## Back-of-the-envelope estimation

**Assumptions** (illustrative): 10 M new pastes/day, 10:1 read:write, average paste 10 KB, metadata ~500 B, keep data 5 years (most pastes expire much sooner — this is a worst case).

**Traffic**

```
Write QPS:   10 M / 86,400 s      ≈ 116 /s     (peak ~3x  ≈ 350 /s)
Read QPS:    116 × 10             ≈ 1,160 /s   (peak     ≈ 3,500 /s)
```

**Storage**

```
Content per day:    10 M × 10 KB   = 100 GB / day
Content per year:   100 GB × 365   ≈ 36.5 TB / year
5 years:                           ≈ 183 TB   → object storage territory

Metadata per day:   10 M × 500 B   = 5 GB / day
5 years:            5 GB × 365 × 5 ≈ 9 TB     → a sharded/managed DB, not one box
```

**Keys**

```
Total pastes in 5 years:  10 M × 365 × 5 ≈ 18 B
62^6 ≈ 57 B   (enough by count, but ~1/3 full → easy to guess valid keys)
62^8 ≈ 218 T  (only ~1 in 12,000 random guesses hits a real paste)
→ use 8 random base62 characters (or more for private pastes)
```

**Bandwidth**

```
Ingress:  116 /s × 10 KB    ≈ 1.2 MB/s
Egress:   1,160 /s × 10 KB  ≈ 12 MB/s     (peaks and big pastes push this higher)
```

**Cache**

```
Daily reads:            ~100 M
20% hot set:            100 M × 0.2 × 10 KB ≈ 200 GB   (upper bound;
                        repeat reads of the same paste shrink it a lot)
```

**Takeaway:** QPS is modest. The design is driven by **storage volume (~180 TB of blobs)**, **expiry**, and **key secrecy** — not raw traffic.

---

## API design

REST over HTTPS ([API styles](../../../basics/02-client-server-and-apis/02-api-styles.md)).

### Create

```http
POST /api/v1/pastes
Authorization: Bearer <token>          // optional; anonymous allowed
Content-Type: application/json

{
  "content": "def hello():\n    print('hi')\n",
  "title": "snippet",
  "language": "python",
  "visibility": "unlisted",           // public | unlisted | private
  "expires_in": "1d"                   // 10m | 1h | 1d | 1w | never | burn_after_read
}
```

```http
201 Created
{
  "key": "Xk92pQa7",
  "url": "https://paste.example/Xk92pQa7",
  "raw_url": "https://paste.example/raw/Xk92pQa7",
  "expires_at": "2026-10-21T09:00:00Z"
}
```

For large pastes (say > 1 MB), the server can instead return a **pre-signed upload URL** so the client uploads straight to object storage (see Deep dive 1).

### Read

```http
GET /api/v1/pastes/Xk92pQa7          → JSON: metadata + content
GET /raw/Xk92pQa7                    → text/plain body
```

| Case | Status ([HTTP](../../../basics/01-networking-fundamentals/03-http-https.md)) |
|---|---|
| Found | `200` |
| Never existed | `404 Not Found` |
| Existed but expired / burned | `410 Gone` (or `404` if you don't want to confirm it existed) |
| Private, not the owner | `404` — don't reveal that it exists |

### Delete

```http
DELETE /api/v1/pastes/Xk92pQa7       → 204 (owner only)
```

---

## Data model

### `pastes` (metadata) — key-value or SQL

| Column | Notes |
|---|---|
| `paste_key` (PK) | 8-char random base62 |
| `owner_id` | Nullable (anonymous) |
| `title`, `language` | Small strings |
| `visibility` | public / unlisted / private |
| `size_bytes` | |
| `content_ref` | Object storage key, e.g. `pastes/Xk/Xk92pQa7` — or the content itself if small (Deep dive 1) |
| `content_hash` | Optional, for dedup or abuse detection |
| `created_at`, `expires_at` | `expires_at` indexed for cleanup |
| `burn_after_read` | bool |

Secondary index: `(owner_id, created_at)` for "my pastes".

### Paste content — object storage

```
bucket:  pastes-content
key:     pastes/Xk/Xk92pQa7      (key prefix spreads load)
body:    raw text (optionally gzip-compressed; text compresses well)
```

### Which store and why

| Data | Store | Why |
|---|---|---|
| Metadata | Key-value NoSQL (or sharded Postgres) | Get-by-key access; ~9 TB over 5 years; built-in TTL in many NoSQL stores ([SQL vs NoSQL](../../../basics/04-databases/01-sql-vs-nosql.md)) |
| Content | [Object storage](../../../basics/06-building-blocks/06-object-storage.md) (S3-style) | Cheap per GB, very durable, scales without limit; DBs are expensive and slow for 10 MB blobs |
| Hot pastes | Redis + CDN | Fast repeated reads ([caching](../../../basics/06-building-blocks/03-caching.md)) |

Metadata is looked up by its primary key [index](../../../basics/04-databases/02-indexing.md); as it grows, [shard](../../../basics/04-databases/05-sharding-and-partitioning.md) by `paste_key`.

---

## High-level architecture

```
                         ┌──────────────────────┐
   Users ──────────────► │ CDN (public pastes,  │
                         │ raw text, static UI) │
                         └──────────┬───────────┘
                                    ▼
                         ┌──────────────────────┐
                         │    Load balancer     │
                         └──────────┬───────────┘
                ┌───────────────────┼───────────────────┐
                ▼                   ▼                   ▼
        ┌──────────────┐    ┌──────────────┐    ┌──────────────┐
        │ App server 1 │    │ App server 2 │    │ App server N │  stateless:
        │              │    │              │    │              │  auth, rate limit,
        └──┬────┬───┬──┘    └──────────────┘    └──────────────┘  validation
           │    │   │
           │    │   └──────────────────────────────┐
           │    ▼                                  ▼
           │  ┌──────────────────┐        ┌───────────────────────┐
           │  │ Redis cache      │        │ Metadata DB           │
           │  │ key → metadata   │        │ (KV, sharded by key,  │
           │  │ (+ small content)│        │  replicated, TTL)     │
           │  └──────────────────┘        └───────────────────────┘
           ▼
   ┌──────────────────────────────┐
   │ Object storage (content)     │◄───── lifecycle rules delete
   │ pastes/Xk/Xk92pQa7           │       expired objects
   └──────────────────────────────┘
                 ▲
                 │ delete blobs for expired keys
   ┌─────────────┴──────────────┐
   │ Cleanup worker (scheduled) │ ── scans metadata by expires_at
   └────────────────────────────┘
```

App servers are stateless, so the tier scales by adding servers behind the [load balancer](../../../basics/06-building-blocks/01-load-balancer.md) ([horizontal scaling](../../../basics/03-core-scalability-concepts/01-vertical-vs-horizontal-scaling.md)).

### Write path — create a paste

1. Client `POST`s; the LB routes to any app server ([client-server](../../../basics/02-client-server-and-apis/01-client-server-model.md)).
2. App server applies the [rate limit](../../../basics/06-building-blocks/07-rate-limiter.md) (per IP for anonymous, per user otherwise) and checks size ≤ 10 MB.
3. Generate an 8-char random key (Deep dive 2).
4. **Upload content to object storage first** under `pastes/<prefix>/<key>`.
5. **Then** insert metadata with "put if not exists" on `paste_key`. Key collision (very rare) → generate a new key and retry.
6. Return `201` with the URL.

Ordering matters: content first, metadata second. If the server crashes in between, you get an **orphan blob** (harmless, cleaned up later) rather than **metadata pointing at nothing** (a broken paste).

### Read path — open a paste

1. Request hits the [CDN](../../../basics/06-building-blocks/04-cdn.md). Public paste cached there → served from the edge.
2. Otherwise → LB → app server → Redis lookup by key.
3. Cache miss → metadata DB → populate Redis with TTL = `min(default_ttl, expires_at - now)`.
4. Check: expired → `410`; private and not owner → `404`; burn-after-read → see Deep dive 3.
5. Fetch content: small → from cache/DB; large → from object storage (or redirect the client to a short-lived pre-signed URL).
6. Return it. Set `Cache-Control` according to visibility (Deep dive 4).

---

## Deep dives

### 1. Where does the content live?

| Option | How | Pros | Cons |
|---|---|---|---|
| **Inline in the DB** | `content` column (TEXT/BLOB) | One read, one write, simple | 180 TB of blobs in a DB is costly; big rows slow down backups, replication, caching |
| **Object storage only** | DB holds metadata + pointer | Cheap, durable, unlimited | Two hops per read (DB + object store); object store latency is higher than a DB/cache read |
| **Hybrid** | Inline if < ~a few KB, object storage otherwise | Most pastes are small → one hop; big ones don't bloat the DB | Two code paths |
| **Client uploads directly** (pre-signed URL) | Server hands out a signed URL; client PUTs to object storage | App servers never carry 10 MB bodies | Extra round trip; must confirm upload before marking paste live |

**Recommendation:** **hybrid** — small pastes inline (or at least cached in Redis), everything else in object storage. Use pre-signed uploads only for the largest pastes.

### 2. Generating the key

| Option | Pros | Cons |
|---|---|---|
| **Counter + base62** (as in the URL shortener) | No collisions, short | **Sequential = guessable.** Anyone can walk `...a1`, `...a2` and read every unlisted paste ❌ |
| **Hash of content** | Natural dedup | Same content → same URL (privacy leak: "does anyone have this paste?"); collisions on truncation |
| **Random 8 chars + put-if-absent** | Unguessable, simple, no coordinator | Rare collision → retry |
| **Pre-generated random keys (KGS)** | Unguessable, no retries on the hot path | Extra service and storage of unused keys |

**Recommendation:** **random base62 from a cryptographically secure RNG**, 8 characters, with a conditional insert to catch the rare collision. At 18 B pastes out of 218 T possible keys, a collision happens about once per 12,000 inserts — one cheap retry. Use more characters (say 12+) for private/burn-after-read pastes. This is the key difference from the shortener; general ID schemes are in the [Unique ID Generator](../03-unique-id-generator/architecture.md) design.

### 3. Expiry and cleanup

Expired pastes must **stop being served immediately** and **eventually stop costing storage**.

| Mechanism | Role |
|---|---|
| **Check on read (lazy)** | Every read compares `expires_at` with now → `410`. This is what guarantees correctness. |
| **Cache TTL ≤ remaining lifetime** | A cached copy can't outlive the paste |
| **DB-native TTL** (e.g. DynamoDB/Cassandra TTL) | The store deletes metadata rows itself, some time after expiry |
| **Scheduled cleanup worker** | Scans `expires_at < now` in batches, deletes the blob, then the metadata row |
| **Object storage lifecycle rules** | Safety net: e.g. delete objects under an `expiring/1d/` prefix after N days; also sweeps orphan blobs |

**Recommendation:** lazy check on read for correctness + background worker (or native TTL) for space. Make deletion order **blob → metadata** idempotent, so a crashed worker can simply re-run.

**Burn after reading:** the first successful read must atomically flip state, e.g. a conditional delete/update (`DELETE ... WHERE key = ? AND burned = false`). Only the request that wins gets the content; everyone else gets `410`. Never cache these pastes, anywhere.

### 4. Caching, CDN, and visibility

| Visibility | Cacheable where | Headers |
|---|---|---|
| **Public** | CDN + Redis + browser | `Cache-Control: public, max-age=<≤ remaining TTL>` |
| **Unlisted** | Redis; CDN OK only if you accept that anyone with the URL can fetch it (they can anyway) | `Cache-Control: public, max-age=short` or `private` to be safe |
| **Private** | Redis only, after [auth](../../../basics/02-client-server-and-apis/04-authentication-and-authorization.md) check on every request | `Cache-Control: private, no-store` |
| **Burn after reading** | Nowhere | `no-store` |

- On delete, purge the CDN entry and delete the Redis key.
- Pastes are **immutable** (no editing), so the usual cache-invalidation pain only shows up on delete/expiry.
- A paste going viral (linked from a big forum) → CDN absorbs it; that's the main reason to put public pastes on the edge.

### 5. Abuse

- Rate limit creation per IP/user; CAPTCHA for anonymous bursts.
- Size cap at the LB/app server so 10 GB uploads die early.
- Asynchronous scanning for leaked secrets, malware, or illegal content (queue the new paste key → scanner → takedown), so creation isn't slowed down.
- Don't render pastes as HTML — serve raw text as `text/plain` with `X-Content-Type-Options: nosniff`, and escape when highlighting, to avoid XSS.

---

## Scaling, bottlenecks & failures

| What breaks first | Why | Fix |
|---|---|---|
| **Storage cost** | ~36 TB/year of blobs | Object storage, compression (text often compresses several-fold), aggressive expiry defaults, cold storage tiers for old "never expire" pastes |
| **Metadata DB size** | ~9 TB over 5 years | Shard by `paste_key`; delete expired rows; read [replicas](../../../basics/04-databases/04-replication.md) |
| **Object store read latency** | Every miss = DB + object store | Cache small/hot content in Redis; CDN for public pastes |
| **One viral paste** | Hot key | CDN + local in-memory cache on app servers |
| **Big uploads tying up app servers** | 10 MB bodies through the app tier | Pre-signed direct uploads |
| **Spam floods** | Free anonymous writes | Rate limiting, CAPTCHA, scanning |

**Failure behaviour:**

- **Redis down** → reads go to DB + object store; slower but working.
- **Object storage degraded** → small inline pastes still work; large ones fail with `503` and retry.
- **Metadata shard down** → its replica takes over; other shards unaffected.
- **Cleanup worker down** → nothing visible to users (reads still check `expires_at`); storage just grows until it catches up.

---

## Trade-offs summary

| Decision | Chosen | Gave up |
|---|---|---|
| Content storage | Hybrid: small inline, large in object storage | Single code path |
| Metadata store | Key-value, sharded by key | Rich queries (search, analytics need a separate pipeline) |
| Key generation | 8 random base62 chars + conditional insert | The shortest possible keys; zero retries |
| Expiry | Lazy check + background cleanup + TTL | Instant reclaim of storage |
| Write order | Blob first, then metadata | Some orphan blobs to sweep up |
| Caching | CDN for public, Redis for all, nothing for burn-after-read | Simplicity; must purge on delete |
| Mutability | Pastes are immutable | Editing (a new version = a new paste) |

---

## Interview checklist

- Contrast with the URL shortener: **bigger payload, expiry, and unguessable keys**.
- Estimate: QPS is small; **storage (~180 TB blobs) drives the design**.
- **Split metadata (DB) from content (object storage)**; explain why blobs don't belong in the DB.
- **Random, secure keys**, and why counters are wrong for unlisted pastes.
- Write ordering: **blob first, metadata second**.
- **Expiry**: lazy check on read + cleanup worker/TTL + lifecycle rules; `410 Gone`.
- **Burn after reading** with an atomic conditional delete.
- Caching rules per **visibility**; CDN for public pastes only.
- Abuse: rate limits, size caps, async content scanning, serve raw as `text/plain`.
