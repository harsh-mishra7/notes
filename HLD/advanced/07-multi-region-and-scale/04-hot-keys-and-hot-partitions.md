# Hot Keys and Hot Partitions

## Brief

**A hot key is a single key that gets so much more traffic than the others that the one partition holding it becomes overloaded, even though the rest of the cluster is idle.**

[Sharding](../../basics/04-databases/05-sharding-and-partitioning.md) and [consistent hashing](../../basics/05-distributed-systems-theory/03-consistent-hashing.md) spread **keys** evenly across machines. They do nothing to spread **traffic** on a single key. One key always lives on one partition (plus its replicas), so if a million requests per second hit that key, they all hit that one machine.

Real traffic is skewed — a handful of celebrities, products and videos get most of the attention. Hot keys aren't an edge case; at scale they're guaranteed.

---

## The problem it solves: one shard melts, the rest are idle

A social app shards posts by `post_id` across 10 Redis nodes, each good for ~100k ops/sec. Total capacity: 1M ops/sec. A celebrity with 100M followers posts.

```
               requests/sec on each node (capacity: 100k)

Node 0  ██                                   20k
Node 1  ██                                   18k
Node 2  ████████████████████████████████… 900k  ← celebrity's post lives here ❌
Node 3  ██                                   21k
...
Node 9  ██                                   19k

Cluster is ~10% utilized overall, yet Node 2 is at 900% and timing out.
```

Adding more nodes does **nothing** — the hot key still lives on exactly one of them. The basics note introduced this as the [celebrity problem](../../basics/04-databases/05-sharding-and-partitioning.md); this note goes deep on detecting and fixing it.

---

## The analogy that makes it click

**One checkout lane with a celebrity signing autographs.**

A supermarket has 10 checkout lanes, and shoppers are spread evenly across them by the first letter of their name. Then a celebrity sets up in lane 3. Everyone wants lane 3. The other nine cashiers stand around while lane 3's line goes out the door.

Opening an 11th lane doesn't help. What helps: put the celebrity at several lanes (**splitting**), hand out pre-signed photos at the door (**caching**), or tell people "one photo per group" (**coalescing**).

---

## The vocabulary

| Term | Meaning |
|---|---|
| **Hot key** | A single key receiving a disproportionate share of reads or writes. |
| **Hot partition / hot shard** | A partition overloaded because of one or more hot keys (or a bad key choice). |
| **Skew** | Uneven distribution of data or traffic across partitions. |
| **Zipf / power-law distribution** | A few items get most of the traffic, a long tail gets very little. Typical of real workloads. |
| **Key salting** | Appending a suffix to a key to spread it over several partitions. |
| **Request coalescing** | Merging many identical in-flight requests into one backend call. |
| **Adaptive capacity** | A database automatically shifting throughput (or splitting partitions) toward hot keys. |

---

## Where hot keys come from

| Cause | Example | Hot for |
|---|---|---|
| **Celebrity / popular entity** | A famous account's profile, a viral tweet | Reads |
| **Flash sale / limited stock** | 10,000 people buying the same 500 phones at 12:00 | Writes (inventory) |
| **Viral counter** | View count / like count of a viral video | Writes |
| **Bad partition key** | Partition by `date` → all of today's writes hit one partition | Writes |
| **Sequential keys with range sharding** | Auto-increment IDs or timestamps → newest range takes every insert | Writes |
| **Default / null values** | Many rows with `country = NULL` or `tenant = "default"` | Both |
| **Global config / feature flag key** | Every request reads `config:global` | Reads |

Note the split: **read-hot** and **write-hot** keys need different fixes. Reads can be copied; writes to one value must eventually meet in one place.

---

## Symptoms

- **One node** at high CPU / network while the others are calm.
- **p99 latency spikes** for requests touching certain keys; other requests are fine.
- **Throttling errors** on one partition (e.g. DynamoDB `ProvisionedThroughputExceededException`) even though table-level capacity isn't used up.
- **Kafka consumer lag** on a single partition while others are near zero (key-based partitioning with a skewed key).
- **Cascading failure**: the hot node dies, its keys move to a neighbor, the neighbor dies too.

---

## Detection

| Method | How |
|---|---|
| **Per-partition metrics** | Plot request rate / CPU per shard, not just cluster averages. Averages hide hot spots. |
| **Top-K key sampling** | Sample requests at the client or proxy and count keys with a heavy-hitter algorithm (Count-Min Sketch + heap, Space-Saving). Cheap and runs in real time. |
| **Built-in tools** | `redis-cli --hotkeys` (needs an LFU eviction policy); DynamoDB CloudWatch Contributor Insights shows most-accessed keys. |
| **Business signals** | You often know in advance: a sale at noon, a big match, a celebrity launch. Pre-warm. |

Detect automatically, so the system can switch a key to "hot mode" (e.g. local caching or splitting) without a human.

---

## Fix 1: Local in-process cache (read-hot)

Keep a tiny cache **inside each app server** for the hottest keys, with a short TTL (1–5 s).

```
BEFORE                                  AFTER
App 1 ─┐                                App 1 [local: post:42] ─┐
App 2 ─┼─► Redis node 2  (900k/s) ❌     App 2 [local: post:42] ─┼─► Redis node 2  (~200/s ✅)
...    │                                ...                     │   each app refreshes
App 200┘                                App 200 [local: post:42]┘   once per TTL
```

200 app servers refreshing once per second = 200 req/s to Redis instead of 900k. The price: data can be up to TTL seconds stale — perfectly fine for a like count or a post body. See [caching](../../basics/06-building-blocks/03-caching.md) for local vs distributed caches.

---

## Fix 2: Request coalescing (read-hot)

When many requests for the same key arrive at once and the value isn't cached, send **one** request to the backend and share the result with all waiters.

```
Without coalescing:  1000 requests for post:42 (cache miss) ──► 1000 DB queries ❌

With coalescing:     req 1 ──► DB query ──┐
                     req 2 ──► wait ───────┤
                     ...                   ├──► all 1000 get the same result
                     req 1000 ─► wait ─────┘    (1 DB query ✅)
```

This also solves the [cache stampede](../../basics/06-building-blocks/03-caching.md) when a hot key expires. Go's `singleflight` package is the classic implementation; CDNs and caching proxies (Varnish, Nginx `proxy_cache_lock`) call it request collapsing.

---

## Fix 3: Replicate the hot key (read-hot)

Store copies of the hot key on several nodes and spread reads across them.

```
post:42  →  stored as  post:42#r0 (node 2), post:42#r1 (node 5), post:42#r2 (node 8)
read     →  pick a random copy
write    →  update all copies (rare for read-hot keys, so that's OK)
```

Or more simply, add **read replicas** for the hot shard. Both multiply read capacity for that key. Writes get more expensive, so this only fits read-heavy keys.

---

## Fix 4: Key salting / write sharding with aggregation (write-hot)

Split one logical key into N physical sub-keys spread across partitions. Writes go to a random sub-key; reads combine them.

```
Logical key: views:video_99

Write:  INCR  views:video_99#{random 0..9}

        #0 ─► node 1     #1 ─► node 4     #2 ─► node 7   ...  #9 ─► node 3
        1,204            1,187            1,231               1,199

Read:   sum(#0 .. #9) = 12,034
```

| | Single key | Salted into N |
|---|---|---|
| Write throughput | 1 partition's limit | ~N × partition limit ✅ |
| Read cost | 1 lookup | N lookups (or 1 scatter-gather) ❌ |
| Consistency of total | Exact at any instant | Exact once all sub-writes land |

Make it cheaper to read:

- **Periodic aggregation**: a background job sums the sub-counters every few seconds into `views:video_99:total`, and readers read only that.
- **Buffer in memory**: each app server counts locally and flushes `+N` every second, turning 1M writes/s into one write per server per second.
- **Salt only hot keys**: keep normal keys unsalted, and keep a small "hot list" telling readers which keys are split and into how many parts.

This is the classic **sharded counter** pattern, and the same idea used for view counts, likes and rate-limit counters.

---

## Fix 5: Flash sales — split the inventory

Selling 1,000 units of one product means every buyer decrements one row. Salting a counter doesn't work directly, because the total must never go below zero.

```
Split stock into buckets, each owned by one partition:

  stock:phone#0 = 100   stock:phone#1 = 100   ...   stock:phone#9 = 100

Buyer → pick a random bucket → atomic decrement-if-positive
        bucket empty? → try another bucket
        all empty?    → sold out
```

Each bucket is an independent atomic counter, so no overselling, and write load is spread 10 ways. Add a **queue** in front so a spike of buyers is absorbed and processed at a steady rate (see [message queues](../../basics/06-building-blocks/05-message-queues.md) and [backpressure](../04-event-driven-architecture/05-backpressure.md)), and a [rate limiter](../../basics/06-building-blocks/07-rate-limiter.md) to drop bots.

---

## Fix 6: Change the design

Sometimes the right fix is upstream:

- **Better partition key**: `user_id + date` instead of `date`; hash instead of range for sequential IDs.
- **Fan-out on read for celebrities**: a news feed pushes normal users' posts into followers' feeds, but merges celebrity posts at read time — so one celebrity post isn't 100M writes. See [news feed](../08-case-studies/03-news-feed.md).
- **CDN for public content**: a viral post or video page that's the same for everyone can be served from the [CDN](../../basics/06-building-blocks/04-cdn.md) edge and never reach your shards.
- **Dedicated capacity**: with directory-based sharding, move a known whale (huge tenant) to its own partition.

---

## Fix 7: Adaptive capacity (managed databases)

**DynamoDB** is the standard example. Each partition has a throughput limit (about 3,000 read units and 1,000 write units per second). Historically, a table's capacity was split evenly across partitions, so one hot partition got throttled while the table had capacity to spare.

DynamoDB now handles much of this automatically:

- **Adaptive capacity** lets a hot partition borrow unused throughput from the table, instantly.
- **Split for heat**: if a partition stays hot, DynamoDB splits it so its keys spread across more partitions.

The limit it can't beat: **a single item (one partition key value, one sort key value) is still capped by one partition.** Splitting can separate hot *keys* from each other, but can't split one hot *key*. That's when you still need salting or caching.

Other systems have similar mechanisms: Bigtable and Spanner split and move ranges based on load; Cassandra does not do this automatically, so key design matters more there.

---

## Choosing a fix

| Situation | Best first fix |
|---|---|
| Read-hot, staleness OK | Local cache + request coalescing |
| Read-hot, public content | CDN |
| Read-hot, needs fresher data | Read replicas / replicated key |
| Write-hot counter | Salting + periodic aggregation, or in-memory buffering |
| Write-hot with a hard limit (stock, seats) | Split inventory into buckets + queue |
| Hot because of a bad key | Redesign the partition key |
| On DynamoDB | Adaptive capacity helps automatically; salt for single-item hot spots |

---

## Where it shows up

| System / scenario | Hot key | Typical handling |
|---|---|---|
| **Social feeds** (celebrity posts) | Post and profile of a huge account | Local caching, CDN, read-time merge for celebrities |
| **E-commerce flash sales** | One SKU's inventory row | Inventory buckets, queueing, rate limiting |
| **Video platforms** (viral view counts) | View counter for one video | Sharded counters, batched/approximate counts updated periodically |
| **Kafka** | One message key (e.g. a huge customer) | Better key choice, splitting that key, or dedicated topic |
| **Memcached at Facebook** (as described in their 2013 paper) | Popular keys across many web servers | Leases to prevent stampedes, replicating hot data within pools |

---

## Gotchas

- **Salting breaks ordering and point lookups.** You can't fetch "the value" with one GET anymore; every reader must know the key is split.
- **Over-salting hurts reads.** 100 sub-keys means 100 reads to get the total. Split only as much as needed.
- **Local caches multiply staleness.** Different servers may show slightly different values for a few seconds. Fine for counts, not for balances.
- **Hotness moves.** Yesterday's viral video is cold today. Static "hot lists" go stale; automate detection.
- **Retries make it worse.** Throttled clients retrying immediately add load to the already-hot partition. Use backoff with jitter — see [retries](../../basics/05-distributed-systems-theory/04-idempotency-retries-timeouts.md).
- **Replicas don't fix write-hot keys.** Every replica still applies every write.

Related: [geo-replication](01-geo-replication.md), [graceful degradation and load shedding](../06-reliability-and-observability/03-graceful-degradation-and-load-shedding.md).
