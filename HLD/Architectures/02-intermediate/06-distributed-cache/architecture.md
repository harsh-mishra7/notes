# Distributed Cache (Redis / Memcached) — Architecture

## Brief

**A distributed cache is a cluster of in-memory key-value servers that many application servers share, so hot data can be read in well under a millisecond instead of hitting the database.**

You call `GET user:42` / `SET user:42 {...} EX 300`, and the cluster figures out which machine holds that key. The goal is to look like **one giant, very fast hash map** — even though the data is spread over dozens of machines that can crash at any time.

This note designs the cache **itself** (the Redis/Memcached side), not how an app uses it. For using a cache — cache-aside, write-through, TTLs, eviction basics — see [Caching](../../../basics/06-building-blocks/03-caching.md).

---

## The analogy that makes it click

**A distributed cache is a row of coat-check counters at a giant concert.**

- One counter can't handle 50,000 people, so there are 20 counters. Your ticket number decides which counter holds your coat (**sharding by key**).
- Every counter has a backup attendant who copies down each coat that comes in (**replica**). If an attendant faints, the backup takes over (**failover**).
- Counters are small. When a rack is full, the coat untouched the longest gets moved out (**eviction**).
- A celebrity's coat gets checked out and back in 1,000 times — that one counter has a huge line (**hot key**).
- Everything's in the cloakroom, not a vault: if the building loses power, coats can be lost (**memory is volatile**). That's OK — the real owner still has a receipt to recover from (**the database is the source of truth**).

---

## Requirements

### Functional

| # | Requirement |
|---|---|
| F1 | `GET key`, `SET key value [TTL]`, `DELETE key` |
| F2 | Keys expire automatically after their TTL |
| F3 | When memory is full, evict entries using a policy (LRU / LFU / ...) |
| F4 | Atomic operations: `INCR`, compare-and-set, set-if-not-exists |
| F5 | Optional: richer types (hashes, lists, sorted sets) — Redis-style |
| F6 | Optional: persistence so a restart doesn't start completely cold |

### Non-functional

| Property | Target |
|---|---|
| **Latency** | p99 < 1–2 ms inside a data center |
| **Throughput** | ~1 million ops/sec cluster-wide (our design target) |
| **Scalability** | Add nodes to grow memory and throughput, with little data movement |
| **Availability** | Losing one node must not take the cache down ([no single point of failure](../../../basics/03-core-scalability-concepts/04-single-point-of-failure.md)) |
| **Consistency** | Eventual between primary and replica is acceptable — it's a cache, the DB is the source of truth |
| **Durability** | Best effort. Losing a few seconds of writes on a crash is acceptable |

The last two lines matter. Choosing **availability and speed over strict consistency and durability** shapes every decision below.

---

## Back-of-the-envelope estimation

**Assumptions:**
- 1,000,000 ops/sec at peak, ~90% reads / 10% writes
- 500 million keys, average **key + value ≈ 2 KB** (including per-key overhead)
- One cache node: 64 GB RAM usable for data, ~**100k ops/sec** (a common rough figure for a single Redis process with small values; real numbers vary a lot with value size, pipelining, and hardware)
- Replication factor 2 (1 primary + 1 replica)

**Memory**

```
500M keys × 2 KB = 1 TB of data
Plan for ~70% fill (headroom for fragmentation, growth, replication buffers):
1 TB / (64 GB × 0.7) ≈ 23 primary nodes  → round to 24
```

**Throughput**

```
1,000,000 ops/s / 100,000 ops/s per node = 10 nodes
Memory needs 24 primaries, which already covers throughput.
```

**Total nodes**

```
24 primaries × 2 (with replicas) = 48 nodes
(replicas can also serve reads if stale reads are OK)
```

**Network**

```
1M ops/s × 2 KB = 2 GB/s ≈ 16 Gbps cluster-wide
Per primary: 16 / 24 ≈ 0.7 Gbps — fine on 10/25 Gbps NICs,
but a single HOT key with large values can saturate one node's NIC.
```

Takeaway: **memory** is usually the first sizing constraint; a **hot key** is usually the first thing to actually break.

---

## API design

Clients talk to the cache over a simple **TCP text/binary protocol**, not HTTP — HTTP headers would add overhead on every tiny request. Redis uses RESP (REdis Serialization Protocol); Memcached has its own text and binary protocols.

### Core commands

```
SET   user:42 '{"name":"Asha","plan":"pro"}' EX 300   → OK
GET   user:42                                          → '{"name":"Asha",...}'  or (nil)
DEL   user:42                                          → 1
EXPIRE session:abc 1800                                → 1
TTL   session:abc                                      → 1793
INCR  pageviews:2026-10-20                             → 1042         (atomic)
SET   lock:order:9 worker-7 NX PX 30000                → OK / (nil)   (only if not exists)
MGET  user:1 user:2 user:3                             → [v1, nil, v3] (batch)
```

### Optional data-structure commands (Redis-style)

```
HSET   user:42 name Asha plan pro       # hash: update one field
ZADD   leaderboard 9800 player:7        # sorted set
ZREVRANGE leaderboard 0 9 WITHSCORES    # top 10
LPUSH  queue:emails '{...}'             # list
```

### What a request looks like on the wire (RESP)

```
Client sends:  *2\r\n$3\r\nGET\r\n$7\r\nuser:42\r\n
               (an array of 2 bulk strings: "GET", "user:42")
Server sends:  $28\r\n{"name":"Asha","plan":"pro"}\r\n
```

Clients **pipeline** many commands on one connection (send 50, then read 50 replies) to avoid paying a round trip per command.

---

## Data model

Inside each node:

```
┌────────────────────── Cache node ───────────────────────┐
│                                                          │
│  Main hash table:   key ──► entry                        │
│                     entry = { value, type, expire_at,    │
│                               lru_clock / lfu_counter }  │
│                                                          │
│  Expiry index:      keys that have a TTL                 │
│                                                          │
│  Memory allocator:  slab classes (Memcached) or          │
│                     jemalloc (Redis)                     │
│                                                          │
│  Replication log:   in-memory backlog of recent writes   │
│  (optional) AOF:    append-only file on disk             │
└──────────────────────────────────────────────────────────┘
```

Cluster-level metadata:

| Data | Where | Why |
|---|---|---|
| **Key → shard map** (e.g. 16,384 hash slots → node) | Every node + cached in smart clients | Route each key to the right node in one hop |
| **Cluster membership & health** | Gossiped between nodes, or a config service (ZooKeeper/etcd) | Know who's alive and who owns what |
| **Primary ↔ replica pairs** | Same as above | Know whom to promote on failure |

**Key naming convention** (app-side, but worth stating): `entity:id[:field]` — e.g. `user:42`, `feed:42:page:1`. It keeps keys readable and avoids collisions between teams.

---

## High-level architecture

```
     ┌──────────┐  ┌──────────┐  ┌──────────┐
     │  App 1   │  │  App 2   │  │  App 3   │    each app has a "smart" client
     │ [client] │  │ [client] │  │ [client] │    with a cached copy of the
     └────┬─────┘  └────┬─────┘  └────┬─────┘    slot → node map
          │             │             │
          │   hash(key) → slot → node  (direct connection, 1 hop)
          ▼             ▼             ▼
 ┌──────────────────────────────────────────────────────────────┐
 │                      CACHE CLUSTER                            │
 │                                                               │
 │  ┌─────────────┐   ┌─────────────┐        ┌─────────────┐     │
 │  │ Shard A     │   │ Shard B     │  ...   │ Shard N     │     │
 │  │ slots 0-682 │   │ 683-1365    │        │ ...-16383   │     │
 │  │ ┌─────────┐ │   │ ┌─────────┐ │        │ ┌─────────┐ │     │
 │  │ │ Primary │ │   │ │ Primary │ │        │ │ Primary │ │     │
 │  │ └────┬────┘ │   │ └────┬────┘ │        │ └────┬────┘ │     │
 │  │ async│repl. │   │      │      │        │      │      │     │
 │  │ ┌────▼────┐ │   │ ┌────▼────┐ │        │ ┌────▼────┐ │     │
 │  │ │ Replica │ │   │ │ Replica │ │        │ │ Replica │ │     │
 │  │ └─────────┘ │   │ └─────────┘ │        │ └─────────┘ │     │
 │  └─────────────┘   └─────────────┘        └─────────────┘     │
 │         ▲                 ▲                      ▲            │
 │         └──────── gossip: heartbeats, slot map, ┘            │
 │                   failure reports, failover votes             │
 └──────────────────────────────────────────────────────────────┘
          │ (cache miss — handled by the app, not the cache)
          ▼
   ┌──────────────┐
   │   Database   │   source of truth
   └──────────────┘
```

### Flow 1 — A read (`GET user:42`)

1. The client computes `slot = CRC16("user:42") mod 16384` (Redis Cluster's scheme).
2. It looks up `slot → node` in its local map and sends `GET` straight to that primary (or a replica, if reading from replicas is allowed).
3. The node looks up its hash table. If the key's `expire_at` has passed, it deletes it and treats it as a miss.
4. Hit → returns the value (~0.2–1 ms round trip). Miss → returns nil; the **app** loads from the DB and `SET`s it back (cache-aside).

### Flow 2 — A write (`SET user:42 ... EX 300`)

1. Client routes to the shard's **primary** (writes always go to the primary).
2. Primary updates its hash table, sets `expire_at`, and replies **OK immediately**.
3. In the background, the primary streams the write to its replica(s) ([async replication](../../../basics/04-databases/04-replication.md)) and, if enabled, appends it to the AOF.
4. If memory is above the limit, the primary evicts keys before accepting the write.

### Flow 3 — The cluster topology changed

1. A key's slot moved to another node (resharding or failover), but the client's map is old.
2. The old node replies `MOVED 3999 10.0.0.7:6379`.
3. The client retries on the new node and refreshes its slot map. Afterwards routing is one hop again.

---

## Deep dives

### 1. Partitioning: which node holds a key?

| Option | How it works | Pros | Cons |
|---|---|---|---|
| `hash(key) mod N` | N = number of nodes | Trivial | ❌ Adding/removing a node remaps almost every key → mass cache misses (a "cache avalanche") |
| **[Consistent hashing](../../../basics/05-distributed-systems-theory/03-consistent-hashing.md)** with virtual nodes | Keys and nodes on a hash ring | Adding a node moves ~1/N of keys | Ring logic lives in every client; rebalancing is implicit |
| **Fixed hash slots** (Redis Cluster: 16,384) ✅ | `slot = CRC16(key) mod 16384`; slots assigned to nodes | Same "move only a little" benefit; moving data = moving whole slots, explicit and observable | Slot map must be kept in sync |

**Who does the routing?**

| Option | Example | Pros | Cons |
|---|---|---|---|
| **Smart client** ✅ | Redis Cluster clients, Memcached clients with ketama | 1 network hop, no extra tier | Every language needs a good client |
| **Proxy tier** | Twemproxy, Envoy, mcrouter | Dumb clients; central place for routing rules, replicating hot keys, etc. | Extra hop and extra tier to scale |
| **Ask any node, get redirected** | Redis `MOVED` / `ASK` | Self-healing routing | Extra hop when the client map is stale |

**Recommendation:** fixed hash slots + smart clients, with redirect replies as the fallback. Multi-key commands (`MGET`) only work when all keys are in the same slot; **hash tags** (`{user:42}:profile`, `{user:42}:settings` — only the part in `{}` is hashed) force related keys together.

### 2. Replication and failover

Each shard has a primary and 1+ replicas. Replication is **asynchronous**: the primary says OK before the replica has the write.

```
 t0  Client ── SET x=5 ──► Primary ── OK ──► Client
 t1                        Primary ── x=5 ──► Replica   (a few ms later)

 If the primary dies between t0 and t1 → replica never got x=5 → write lost.
```

| Option | Latency | Durability | Availability |
|---|---|---|---|
| **Async replication** ✅ | Fastest | Can lose the last few ms/seconds of writes on failover | High |
| Sync replication (wait for replica ack) | +1 round trip on every write | Better | Write stalls if the replica is slow or down |
| No replicas | Fastest | Lose a whole shard on crash | ❌ Shard is a single point of failure |

For a cache, async is the right call: a lost write just means a future miss and a DB read.

**Failure detection and promotion:**
1. Nodes ping each other constantly ([gossip & failure detection](../../../advanced/01-consensus-and-coordination/05-gossip-and-failure-detection.md)). One node not answering marks the primary as *possibly failed*.
2. Once a **majority of primaries** agree it's unreachable ([quorum](../../../advanced/01-consensus-and-coordination/02-quorums.md)), it's marked *failed* — one node's bad network link isn't enough to trigger a failover.
3. Its replicas ask for votes; the one that wins a majority becomes the new primary ([leader election](../../../advanced/01-consensus-and-coordination/01-leader-election.md)). Redis Cluster does this with a config epoch number so a stale old primary can be told it's been replaced.
4. The new slot map is gossiped; clients get `MOVED` and update.

Alternative: an external coordinator (Redis Sentinel, or ZooKeeper/etcd) watches nodes and promotes replicas. Same idea, decision made outside the data nodes.

**Split brain / [CAP](../../../basics/05-distributed-systems-theory/01-cap-theorem.md):** during a network partition, an old primary on the minority side might keep accepting writes that will be thrown away when it rejoins. Redis Cluster limits this by having a primary stop accepting writes once it can't reach the majority for a timeout. Still: **a distributed cache is an AP-leaning system** — never use it as the only copy of data you can't lose.

### 3. Eviction and expiration

**Expiration** (TTL) and **eviction** (memory full) are different things:

| | Expiration | Eviction |
|---|---|---|
| Trigger | TTL passed | Memory limit reached |
| Which key | Exactly the expired one | Chosen by a policy |

**Expiring keys efficiently:** scanning all keys every second is too expensive. Redis combines two methods:
- **Lazy:** on every access, check `expire_at`; if past, delete and return a miss.
- **Active sampling:** periodically sample a small random batch of keys that have TTLs, delete expired ones, and repeat immediately if many were expired.

**Eviction policies:**

| Policy | Evicts | Good for |
|---|---|---|
| **LRU** (least recently used) | Oldest last-access | General purpose — recency predicts reuse |
| **LFU** (least frequently used) | Lowest access count (decayed over time) | Stable popular items mixed with one-off scans |
| **TTL-based** (volatile-ttl) | Keys closest to expiry | When TTLs reflect importance |
| **Random** | Any key | Cheapest, surprisingly OK |
| **noeviction** | Nothing — writes fail | When the cache is used as a store and must not silently drop data |

**Approximate LRU:** an exact LRU needs a doubly-linked list updated on every read (extra pointers per key, extra work per access). Redis instead keeps a small access timestamp per key and, when evicting, **samples a few keys (default 5) and evicts the oldest of the sample**. Close to true LRU, much cheaper.

**Memory fragmentation:** Memcached pre-carves memory into **slab classes** (chunks of 64 B, 128 B, ...) so there's no fragmentation, at the cost of wasted space inside chunks. Redis uses a general allocator (jemalloc) and can defragment actively.

**Recommendation:** approximate LRU (or LFU for scan-heavy workloads) + lazy & sampled expiry. Size the cluster so eviction is rare; track **evictions/sec** as a key metric.

### 4. Hot keys and thundering herds

Consistent hashing spreads **keys** evenly, not **traffic**. One viral post can send 200k reads/s to one key → one node → that node's CPU or NIC maxes out. See [Hot keys & hot partitions](../../../advanced/07-multi-region-and-scale/04-hot-keys-and-hot-partitions.md).

| Fix | How | Trade-off |
|---|---|---|
| **Read from replicas** | Spread reads of hot shard across its replicas | Slightly stale reads; only scales by replica count |
| **Local (in-process) cache in front** ✅ | App keeps a tiny LRU of the hottest keys for 1–5 s | Brief staleness; most effective fix |
| **Key replication / suffixing** | Store `post:9#0` ... `post:9#9` on different nodes, read a random one | Writes must update all copies |
| **Detect automatically** | Client/proxy samples key frequencies, promotes heavy hitters to local cache | Extra complexity |

**Thundering herd (cache stampede):** a hot key expires → thousands of requests miss at the same instant → all of them hit the database.

| Fix | How |
|---|---|
| **Request coalescing / single-flight** ✅ | Only one request rebuilds; the rest wait for its result. Can use `SET lock:key NX PX 5000` as a short-lived lock ([distributed locks](../../../advanced/01-consensus-and-coordination/04-distributed-locks.md)) |
| **Jittered TTLs** | `TTL = 300 s ± random(30 s)` so many keys don't expire together |
| **Early / probabilistic refresh** | Refresh in the background shortly before expiry |
| **Serve stale while revalidating** | Return the old value while one worker refreshes |

### 5. Persistence and restart behaviour

A pure cache can restart empty, but a cold cache in front of a database means **every request misses** at once — the DB can fall over. So persistence is about **warm restarts**, not durability.

| Option | How | Pros | Cons |
|---|---|---|---|
| **None** (Memcached) | RAM only | Simplest, fastest | Cold start after restart |
| **Snapshot (RDB)** | Fork the process; child writes all data to disk every N minutes | Compact, fast to load | Lose writes since last snapshot; fork can briefly spike memory/latency |
| **Append-only file (AOF)** | Log every write to disk; fsync every second | Lose ≤ ~1 s of writes | Bigger files; needs periodic rewrite/compaction (similar to a [write-ahead log](../../../advanced/03-storage-internals/02-write-ahead-log.md)) |
| **Snapshot + AOF** ✅ (when persistence matters) | Snapshot for fast load, AOF tail for recency | Best of both | More disk I/O |

Plus: on a failover the **replica already has the data**, so persistence matters mostly for whole-cluster restarts. Warm a new node by replicating from a peer before it takes traffic.

### Bonus: threading model

| | Redis | Memcached |
|---|---|---|
| Command execution | Single-threaded event loop (I/O threads optional in newer versions) | Multi-threaded |
| Why | No locks; every command is naturally atomic; simple | Uses all cores on one big box |
| Scale-out | Run more processes/shards per machine | Fewer, bigger processes |

Single-threaded execution is why `INCR` or a Lua script is atomic without locks — and why **one slow command** (`KEYS *`, a huge `SMEMBERS`) blocks every other client on that node.

---

## Scaling, bottlenecks & failures

Unlike app servers, cache nodes are **[stateful](../../../basics/02-client-server-and-apis/03-stateless-vs-stateful.md)**: you can't just add a node behind a load balancer and call it done — data has to move to it, and losing a node loses its data. Most of the problems below come from that fact. When setting uptime targets ([availability vs reliability](../../../basics/03-core-scalability-concepts/03-availability-vs-reliability.md)), remember that a cache outage should degrade **latency**, not **correctness** — but only if the database can actually survive the extra load. In practice many systems can't, which makes the cache's availability just as critical as the DB's.

| What breaks | Symptom | Handling |
|---|---|---|
| **Hot key** | One node at 100% CPU / NIC while others idle | Local cache, replica reads, key replication |
| **Memory full** | Evictions spike, hit ratio drops, DB load rises | Add shards (move slots), shorten TTLs, compress values |
| **Big values / big keys** | Latency spikes, slow replication | Cap value size (e.g. 1 MB), split large collections |
| **Slow commands** | Whole node stalls (single thread) | Ban `KEYS *`, use `SCAN`; slow-log alerting |
| **Primary node dies** | Writes to its slots fail for a few seconds | Gossip detects, quorum confirms, replica promoted; clients retry on `MOVED` |
| **Whole cluster restarts** | Every read misses → DB overloaded | Persistence for warm restart; rate-limit DB fill; warm-up before taking traffic |
| **Adding nodes** | Data must move | Move slots incrementally; keys mid-migration answered with `ASK` redirects |
| **Network partition** | Minority side may diverge | Minority primaries stop taking writes after a timeout; accept small loss |
| **Too many client connections** | Memory per connection, accept storms | Connection pooling in clients, or a proxy tier |

**Multi-region:** usually one cluster **per region**, each filled from that region's DB replicas. Cross-region cache replication is possible ([geo-replication](../../../advanced/07-multi-region-and-scale/01-geo-replication.md)) but invalidations get slower and harder to reason about.

**Consistency with the DB** (see [consistency models](../../../basics/05-distributed-systems-theory/02-consistency-models.md)): the cache is **eventually consistent** with the database. Standard rule: update the DB, then **delete** the cache key (don't set it) so the next read loads the fresh value; short TTLs are the safety net for any missed invalidation.

---

## Trade-offs summary

| Decision | Chosen | Gave up |
|---|---|---|
| Storage medium | RAM | Durability and cost per GB (RAM is far pricier than disk) |
| Partitioning | Fixed hash slots + smart clients | Simple clients; multi-key ops across slots |
| Replication | Asynchronous | Last few writes can be lost on failover |
| CAP stance | Availability + partition tolerance | Strong consistency |
| Eviction | Approximate LRU/LFU by sampling | Exact LRU ordering |
| Expiry | Lazy + sampled active expiry | Expired keys may sit in memory briefly |
| Execution | Single-threaded per shard (Redis) | Using many cores per process; one slow command blocks the shard |
| Persistence | Optional snapshot + AOF | Some write throughput and disk I/O |
| Hot keys | Client-side local cache | A few seconds of staleness |

---

## Interview checklist

- Clarify: pure cache or also a data store? Durability needs? Data types? Size and QPS?
- Estimate memory first (keys × size / usable RAM per node), then ops/s per node.
- **Partitioning:** why not `mod N`; consistent hashing or 16,384 hash slots.
- **Routing:** smart client vs proxy; redirect on stale map.
- **Replication:** async primary → replica; what you lose on failover and why that's OK.
- **Failure detection:** heartbeats/gossip + majority agreement before promoting.
- **Eviction vs expiration**; approximate LRU via sampling; lazy + active expiry.
- **Hot keys** and **cache stampede** — both with concrete fixes.
- **Cold start** problem and persistence options (RDB vs AOF).
- Cache ↔ DB consistency: update DB, then delete key; TTL as safety net.
- Redis vs Memcached: data types/persistence/replication vs simplicity/multi-threading.
