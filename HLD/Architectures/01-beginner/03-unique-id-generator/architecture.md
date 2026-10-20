# Unique ID Generator — Architecture

## Brief

**A distributed unique ID generator hands out IDs that are guaranteed never to repeat, even though hundreds of servers are creating them at the same time without asking each other.**

On one database, `AUTO_INCREMENT` solves this. Once data is [sharded](../../../basics/04-databases/05-sharding-and-partitioning.md) across many machines, there's no single counter to ask — and asking one central counter for every write would be a bottleneck and a [single point of failure](../../../basics/03-core-scalability-concepts/04-single-point-of-failure.md). The goal: **64-bit, roughly time-ordered IDs, generated locally in microseconds.**

---

## The analogy that makes it click

**A Snowflake ID is like a cheque number that includes the date, the branch, and a counter.**

Every bank branch prints cheques. They never phone head office for a number, yet no two cheques in the country clash, because each number is built as:

```
   [ today's date+time ] [ branch number ] [ counter at this branch, this moment ]
```

- Two branches can't clash → different **branch (worker) numbers**.
- One branch can't clash with itself → the **counter** increments within the same moment.
- Yesterday's cheques can't clash with today's → the **time** part moves forward.
- And sorting cheques by number sorts them **by time**, for free.

The only way it breaks: two branches given the **same branch number**, or a branch's clock **running backwards**. Most of this design is about preventing those two things.

---

## Requirements

### Functional

| # | Requirement |
|---|---|
| F1 | Every call returns an ID that is **unique** across the whole system, forever (or for decades) |
| F2 | IDs are **numeric, 64-bit** (fits a `BIGINT` column, efficient to index) |
| F3 | IDs are **roughly sortable by creation time** (newer ID > older ID, approximately) |
| F4 | Optional: batch generation (`give me 100 IDs`) |
| F5 | Optional: decode an ID back into its timestamp / worker for debugging |

Not required: strictly gap-free or strictly ordered IDs across machines. (That would need a single global sequencer — too slow.)

### Non-functional

| Requirement | Target |
|---|---|
| **Low latency** | Microseconds — it's on every write path ([latency vs throughput](../../../basics/03-core-scalability-concepts/02-latency-vs-throughput.md)) |
| **High availability** | If IDs can't be generated, *nothing* can be written ([availability](../../../basics/03-core-scalability-concepts/03-availability-vs-reliability.md)) |
| **Throughput** | ≥ 1 M IDs/s system-wide, scaling horizontally |
| **No coordination per ID** | Machines shouldn't talk to each other to make an ID |
| **Lifetime** | Works for several decades without running out |

---

## Back-of-the-envelope estimation

**Throughput** (assumed)

```
Peak demand:   1,000,000 IDs/s across all services
Workers:       ~200 app servers / ID nodes
Per worker:    1 M / 200 = 5,000 IDs/s ≈ 5 IDs per millisecond
```

**Will 64 bits last?** Classic Snowflake-style layout:

```
 1 bit  | 41 bits                     | 10 bits    | 12 bits
 sign=0 | ms since custom epoch        | worker ID  | sequence
```

```
Timestamp:  2^41 ms = 2,199,023,255,552 ms
            ÷ (1000 × 60 × 60 × 24 × 365.25) ≈ 69.7 years from the chosen epoch

Workers:    2^10 = 1,024 concurrent workers

Sequence:   2^12 = 4,096 IDs per worker per millisecond
            = ~4.1 M IDs/s per worker
            → total ceiling ≈ 1,024 × 4.1 M ≈ 4 billion IDs/s
```

Our need (~5 IDs/ms per worker) uses about 0.1% of the per-worker sequence space. Plenty of headroom.

**Storage impact of the ID choice**

```
1 B rows, 64-bit ID  = 8 GB   per copy of the column
1 B rows, 128-bit ID = 16 GB  per copy
```

Every secondary index that stores the primary key pays this again — one reason 64-bit IDs are preferred over 128-bit UUIDs for very large tables.

---

## API design

Two ways to consume it (see Deep dive 4). The interface is the same idea either way.

### As an in-process library (preferred)

```java
long id = idGenerator.nextId();          // ~sub-microsecond, no network
long[] ids = idGenerator.nextIds(100);
```

### As a network service

```http
GET /v1/ids?count=3

200 OK
{ "ids": [ "1849273648172040193", "1849273648172040194", "1849273648172040195" ] }
```

Return IDs **as strings in JSON**: JavaScript numbers lose precision above 2^53, and a 64-bit ID silently gets corrupted in a browser otherwise.

### Decode (debugging)

```http
GET /v1/ids/1849273648172040193/decode

{ "timestamp": "2026-10-20T09:14:03.112Z", "worker_id": 417, "sequence": 1 }
```

---

## Data model

The generator itself is almost stateless. The only shared state is **who owns which worker ID**, plus (for the counter-based variant) the next free range.

### Worker ID registry — etcd / ZooKeeper

```
/idgen/workers/417  →  { host: "10.2.3.4", pod: "orders-7f9c", started: ... }
                        attached to a lease (TTL ~10 s, renewed by heartbeat)
/idgen/workers/418  →  ...
```

A strongly consistent coordination store is used because two nodes must **never** believe they own the same worker ID ([leader election](../../../advanced/01-consensus-and-coordination/01-leader-election.md) uses the same primitive).

### Optional: last-seen timestamp per worker

```
/idgen/last_ts/417  →  1792500043112     (written every few seconds)
```

On startup, a worker refuses to run if its clock is behind this value (see Deep dive 3).

### Range-allocation variant — SQL table

| Column | Notes |
|---|---|
| `biz_tag` (PK) | e.g. `orders` |
| `max_id` | Highest ID handed out so far |
| `step` | Block size, e.g. 10,000 |
| `updated_at` | |

`UPDATE segments SET max_id = max_id + step WHERE biz_tag = 'orders'` then read `max_id` → the caller owns `(max_id - step, max_id]`. Kept durable with [replication](../../../basics/04-databases/04-replication.md).

---

## High-level architecture

```
   ┌──────────────────────────────────────────────────────────────────┐
   │                        Each application server                   │
   │                                                                  │
   │   request ──► business logic ──► idGenerator.nextId()            │
   │                                        │                         │
   │                          ┌─────────────┴─────────────┐           │
   │                          │  ID library (in-process)  │           │
   │                          │  worker_id = 417          │           │
   │                          │  last_ts, sequence        │           │
   │                          └─────────────┬─────────────┘           │
   │                                        │ INSERT ... id=...       │
   └────────────────────────────────────────┼─────────────────────────┘
               │ at startup:               ▼
               │ claim worker ID     ┌──────────────┐
               │ + heartbeat lease   │  Sharded DB  │
               ▼                     └──────────────┘
   ┌───────────────────────────┐
   │ etcd / ZooKeeper cluster  │   3 or 5 nodes, consensus-based
   │  /idgen/workers/{0..1023} │
   └───────────────────────────┘

   ┌───────────────────────────┐
   │ NTP / time sync           │   keeps every server's clock close;
   │                           │   configured to slew, not step
   └───────────────────────────┘

   Optional, for clients that can't embed the library:

   clients ──► LB ──► [ ID service node A (worker 12) ]
                      [ ID service node B (worker 13) ]  ── same library inside
```

### Flow 1 — worker startup

1. Process starts and connects to etcd.
2. Tries to create `/idgen/workers/{n}` with a lease, for `n = 0, 1, 2, ...` until one succeeds (create-if-not-exists is atomic). It now owns worker ID `n`.
3. Reads `/idgen/last_ts/{n}`; if the local clock is behind it, refuses to start and alerts.
4. Starts heartbeating the lease. Ready to serve.

(Simpler alternative: static config, or a Kubernetes StatefulSet's pod ordinal as the worker ID.)

### Flow 2 — generating an ID (no network at all)

```
now = current_millis() - EPOCH
if now <  last_ts:  handle clock going backwards (Deep dive 3)
if now == last_ts:  sequence = (sequence + 1) & 4095
                    if sequence == 0: spin until next millisecond
else:               sequence = 0
last_ts = now
return (now << 22) | (worker_id << 12) | sequence
```

1. Read the clock.
2. Same millisecond as last time → bump the sequence. Sequence overflowed (4,096 already this ms) → wait for the next millisecond.
3. New millisecond → reset sequence to 0.
4. Shift the three parts into place and OR them together. Done, in well under a microsecond, under a lock or with an atomic compare-and-swap.

### Flow 3 — worker loses its lease

1. Heartbeats to etcd fail (network partition, long GC pause).
2. The worker **stops issuing IDs** as soon as it can't confirm its lease is still valid.
3. Another process may claim ID `n` only after the lease has expired (plus a safety margin), so the two never overlap.

---

## Deep dives

### 1. Choosing the scheme

| Scheme | Size | Sortable by time? | Coordination | Pros | Cons |
|---|---|---|---|---|---|
| **DB auto-increment (single DB)** | 64-bit | ✅ Strictly | Every ID hits the DB | Simple, gap-free-ish | SPOF, write bottleneck, doesn't work once sharded |
| **Multi-master auto-increment** (N DBs, step N, offsets 1..N — the "ticket server" approach Flickr wrote about) | 64-bit | Roughly | Every ID hits a ticket DB | Simple, no clocks | Hard to add servers (step is baked in); network call per ID |
| **Range / segment allocation** | 64-bit | Roughly (per range) | One DB call per block of e.g. 10k IDs | Compact, no clock dependency | Coordinator DB must be HA; IDs reveal volume; restarts waste ranges |
| **UUID v4** | 128-bit | ❌ Random | None | Zero coordination, generate anywhere (even client) | 2x size; random inserts fragment B-tree indexes; not sortable |
| **UUID v7 / ULID** | 128-bit | ✅ ms-ordered | None | No coordination, sortable, standard (UUIDv7 is in RFC 9562) | Still 128-bit |
| **Snowflake-style** | 64-bit | ✅ ms-ordered | Only to assign worker IDs, once | Compact, fast, sortable, decodable | Depends on clocks and unique worker IDs |

**Recommendation:** **Snowflake-style 64-bit IDs** for the core system. Mention that **UUIDv7** is a great choice when 128 bits is acceptable and you'd rather not manage worker IDs, and **range allocation** when you need short, dense numbers (e.g. to feed a [URL shortener](../01-url-shortener/architecture.md)).

### 2. Bit layout — tuning for your system

The 41/10/12 split isn't sacred. Rebalance bits to match your needs:

| Need | Change |
|---|---|
| More than 1,024 workers | Take bits from sequence: 41/13/9 → 8,192 workers, 512 IDs/ms each |
| Want shard routing from the ID | Put a **logical shard ID** in the middle bits; then the ID alone tells you which shard holds the row. Instagram described a 41-bit time / 13-bit shard / 10-bit sequence layout generated inside Postgres. |
| Datacenter awareness | Split worker bits into 5 datacenter + 5 machine bits (the original Twitter layout) |
| Longer lifetime | Use a **recent custom epoch** (e.g. your launch date), not 1970 — that alone gives ~70 years from launch |
| Lower time resolution OK | Use 10 ms ticks: same 41 bits last ~700 years |

### 3. Clocks going backwards

Snowflake's uniqueness assumes time only moves forward on each worker. Real clocks don't cooperate: NTP corrections, VM migrations, leap-second handling, an operator setting the time by hand ([time & clocks](../../../advanced/01-consensus-and-coordination/06-time-and-clocks.md)).

If `now < last_ts`, the worker could re-issue `(timestamp, worker, sequence)` triples it has already used → **duplicate IDs**.

| Strategy | How | Trade-off |
|---|---|---|
| **Wait it out** | If the backward jump is small (< ~5 ms), sleep until the clock passes `last_ts` | Brief latency blip; fine for small jumps |
| **Refuse and alert** | Large jump → throw errors, mark the node unhealthy so the LB/clients stop using it | Node is out of service until the clock recovers |
| **Keep using `last_ts`** | Treat time as `max(now, last_ts)` and keep incrementing the sequence; borrow from the "future" | Never blocks, but drifts ahead if the jump is long |
| **Persist `last_ts`** | Save it every few seconds; refuse to start if the clock is behind | Catches backwards jumps across restarts |
| **Prevent it** | Configure NTP to **slew** (speed up/slow down gradually) instead of stepping | Removes most cases at the source |

**Recommendation:** NTP slewing + **wait for small jumps, refuse and alert for large ones** + persisted `last_ts` checked at startup. Also use a monotonic source within the process where possible.

### 4. Library vs ID service

| | **Embedded library** | **Central ID service** |
|---|---|---|
| Latency | Sub-microsecond, no network | A network round trip per call (mitigate by fetching batches) |
| Availability | Only depends on etcd at startup | The service is a new critical dependency — needs multiple nodes behind an LB |
| Language support | Need a library per language | Any language with HTTP/gRPC |
| Worker IDs needed | One per app process (can be thousands) | One per ID-service node (a handful) |

**Recommendation:** **library** for services you control. Run a small **ID service** (several nodes, each its own worker ID, behind a [load balancer](../../../basics/06-building-blocks/01-load-balancer.md)) for clients that can't embed it — and have them fetch IDs in batches.

### 5. Why time-ordered IDs matter for the database

Most relational databases store the primary key in a B-tree.

- **Time-ordered IDs** insert at the right-hand edge of the tree: hot pages stay in memory, pages fill neatly.
- **Random IDs (UUIDv4)** insert all over the tree: page splits, half-empty pages, more disk I/O and cache misses.

See [indexing](../../../basics/04-databases/02-indexing.md) and [B-trees vs LSM trees](../../../advanced/03-storage-internals/01-b-trees-vs-lsm-trees.md). The flip side: with time-ordered IDs, if the ID is also the **shard key** under range partitioning, all new writes go to the newest shard. Hash the ID for shard placement, or use hash-based [sharding](../../../basics/04-databases/05-sharding-and-partitioning.md).

---

## Scaling, bottlenecks & failures

| What breaks first | Why | Fix |
|---|---|---|
| **Duplicate worker IDs** | Two processes believe they own ID 417 (misconfig, lease bug) | Lease-based claims in a consensus store; stop generating on lease loss; startup checks |
| **Clock jumps backwards** | NTP step, VM migration | See Deep dive 3; alert on clock offset |
| **Sequence exhaustion** | > 4,096 IDs in one ms on one worker | Spin to next ms (brief); add workers or rebalance bits |
| **Worker ID space exhausted** | > 1,024 processes (autoscaling, many short-lived pods) | Recycle IDs via lease expiry; more worker bits; or move generation into a smaller ID-service fleet |
| **etcd / ZooKeeper down** | Can't claim a worker ID | Running workers keep going (they already hold an ID); only new starts are blocked — run 3–5 nodes |
| **Range allocator DB down** (range variant) | No new blocks | Fetch the next block in the background when the current one is ~20% left (double buffering) |
| **Timestamp overflow** | ~70 years after the epoch | Pick a recent epoch; plan the migration decades out |

**Uniqueness, not ordering, is the hard guarantee.** IDs from different workers in the same millisecond aren't ordered relative to each other, and clocks differ by a few ms between machines. Callers must not rely on IDs for exact causal ordering.

---

## Trade-offs summary

| Decision | Chosen | Gave up |
|---|---|---|
| Scheme | Snowflake-style 64-bit | Independence from clocks; needs worker ID management |
| Size | 64-bit | The "generate anywhere, no setup" convenience of UUIDs |
| Ordering | Roughly time-sortable (k-sorted) | Strict global ordering (would need a single sequencer) |
| Deployment | In-process library | Language independence (covered by an optional ID service) |
| Worker IDs | Lease in etcd/ZooKeeper | Zero external dependencies |
| Clock backwards | Wait (small) / refuse (large) | A brief unavailability on that one node |
| Information leakage | IDs reveal creation time (and roughly volume) | Opaque IDs — use a separate random public token if this matters |

---

## Interview checklist

- Ask: **64-bit or 128-bit? Must IDs be sortable? Strictly or roughly? IDs per second?**
- Walk through options: auto-increment → ticket servers → UUID → Snowflake; say why each falls short.
- Draw the **bit layout** and do the math: **2^41 ms ≈ 69.7 years**, 1,024 workers, 4,096 per ms.
- Explain **worker ID assignment** (lease in ZooKeeper/etcd) and what happens on lease loss.
- Handle **clock going backwards** explicitly — the classic follow-up.
- Discuss **sequence overflow** (wait for next ms).
- Mention **B-tree index locality** as the reason to prefer time-ordered over random IDs.
- Library vs service; batch fetching to hide network latency.
- Bonus: return IDs as **strings in JSON** (2^53 precision limit), and that IDs leak creation time.
