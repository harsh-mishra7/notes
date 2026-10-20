# Distributed Message Queue (Kafka) — Architecture

## Brief

**A distributed message queue lets producers write messages to named topics and lets many independent consumers read them, durably, in order (per partition), at very high throughput — with messages kept for days so they can be re-read.**

Here we design a Kafka-like system from scratch: how data is laid out, how it's replicated, how clients find the right server, how consumers coordinate, and what "delivered exactly once" actually means. The mechanics of Kafka itself are covered in [Kafka internals](../../../advanced/04-event-driven-architecture/01-kafka-internals.md); this note is about the **design decisions** and how the pieces fit together end-to-end.

---

## The analogy that makes it click

**A national newspaper archive with many printing presses.**

- Each **newspaper title** (topic) is printed by several **presses in parallel** (partitions). Each press numbers its pages 0, 1, 2, ... (offsets) and never reprints an old page.
- Every press has **two backup presses in other buildings** that copy each page as it's printed (replicas). A page only counts as "published" once the backups have it.
- A **head office** (controller) keeps the master list: which presses exist, which building runs each press, and who takes over if a building burns down.
- **Subscribers** (consumer groups) each keep their own bookmark per press. A big subscriber splits the presses among its staff; a small one has one person read them all.
- The archive throws away issues older than a week (retention) — unless it's the "latest address book" edition, where it keeps only the newest entry per name (compaction).

---

## Requirements

### Functional

| # | Requirement |
|---|---|
| F1 | Create topics with N partitions and a replication factor |
| F2 | **Produce**: append a message (key, value, headers) to a topic; get back (partition, offset) |
| F3 | **Consume**: read messages from a given offset, in order within a partition |
| F4 | **Consumer groups**: split partitions among group members; each group gets every message |
| F5 | **Offset tracking**: consumers commit progress and resume after restart |
| F6 | **Retention** by time/size, and **log compaction** (keep latest per key) |
| F7 | **Replay**: any consumer can rewind to an older offset or timestamp |
| F8 | Configurable **delivery guarantees**: at-most-once, at-least-once, exactly-once |

### Non-functional

| Requirement | Target / reasoning |
|---|---|
| **Throughput** | GB/s per cluster; hundreds of MB/s per broker |
| **Latency** | Single-digit to tens of ms end-to-end at p99 (tunable vs throughput) |
| **Durability** | No acknowledged message lost when one broker (or one rack/AZ) dies |
| **Availability** | Writes continue through a single broker failure |
| **Ordering** | Strict order **within a partition**; no global order |
| **Scalability** | Add brokers to add capacity; thousands of partitions per cluster |

---

## Back-of-the-envelope estimation

All numbers are **estimates** for a large company-wide event bus.

**Assumptions**

- Average 500,000 messages/s in, peak 3x = 1.5M messages/s
- Average message size 1 KB (after batching; compression ignored for simplicity)
- Replication factor (RF) 3
- On average each message is read by 3 consumer groups
- Retention 7 days

**Throughput**

```
Ingress (avg)        = 500,000 × 1 KB          = 500 MB/s     (peak 1.5 GB/s)
Replication traffic  = ingress × (RF − 1)      = 1 GB/s        (peak 3 GB/s)
Disk writes          = ingress × RF            = 1.5 GB/s      (peak 4.5 GB/s)
Egress to consumers  = ingress × 3 groups      = 1.5 GB/s      (peak 4.5 GB/s)
```

Egress is often bigger than ingress — fan-out is the point of the system. Most egress is served from the OS page cache, not disk, because consumers usually read recent data.

**Storage**

```
Per day (1 copy)     = 500 MB/s × 86,400 s      ≈ 43 TB/day
7 days               ≈ 302 TB
× RF 3               ≈ 907 TB  ≈ 0.9 PB
```

**Broker count**

```
Storage: broker with 12 × 8 TB disks = 96 TB, keep ≤ 70% full ≈ 67 TB usable
          907 TB / 67 TB                          ≈ 14 brokers

Network: peak per broker (14 brokers)
   in  = (1.5 GB/s ingress + 3 GB/s replication) / 14  ≈ 0.32 GB/s
   out = (4.5 GB/s egress  + 3 GB/s replication) / 14  ≈ 0.54 GB/s
   25 Gbps NIC ≈ 3 GB/s  → plenty of headroom
```

So **storage, not CPU or network, decides the cluster size** here. Add headroom for a broker failure (its traffic moves to others) → ~18–20 brokers. Tiered storage (Deep dive 6) changes this math.

**Partitions**

```
Assume a safe ~10 MB/s write per partition (estimate; depends on hardware and consumers)
Peak 1.5 GB/s / 10 MB/s                         ≈ 150 partitions minimum
Real clusters: many topics → thousands of partitions; × RF 3 replicas
10,000 partitions × 3 / 20 brokers              ≈ 1,500 replicas per broker  (fine)
```

Also size partitions for the **consumer side**: if one consumer can process 2 MB/s, a 100 MB/s topic needs ≥ 50 partitions to run 50 consumers in parallel.

---

## API design

Clients talk to brokers over a **binary protocol on long-lived TCP connections**, not HTTP/JSON. Why: one connection carries many pipelined requests, messages travel in compressed batches, and per-request overhead must be tiny at millions of messages/s. Below, requests are shown as JSON for readability.

### Client library (what application code sees)

```
producer = Producer(bootstrap="b1:9092,b2:9092",
                    acks="all", enable_idempotence=True,
                    linger_ms=5, batch_size=64KB, compression="lz4")

producer.send(topic="orders", key="user-42", value=bytes, headers={...})
        → Future<{partition: 7, offset: 918273, timestamp: ...}>

consumer = Consumer(bootstrap=..., group_id="billing",
                    enable_auto_commit=False, isolation_level="read_committed")
consumer.subscribe(["orders"])
while True:
    records = consumer.poll(timeout=100ms)
    process(records)
    consumer.commit()                  # commit offsets AFTER processing → at-least-once
consumer.seek(partition=7, offset=900000)   # replay
```

### Wire-level requests (the broker API)

| Request | Purpose |
|---|---|
| `Metadata` | Which brokers exist; for each partition, who is the leader |
| `Produce` | Append record batches to partition leaders |
| `Fetch` | Read from a partition starting at an offset (used by consumers **and** follower replicas) |
| `ListOffsets` | Find earliest/latest offset, or offset for a timestamp |
| `FindCoordinator`, `JoinGroup`, `SyncGroup`, `Heartbeat`, `LeaveGroup` | Consumer group membership |
| `OffsetCommit`, `OffsetFetch` | Save / load a group's progress |
| `InitProducerId`, `AddPartitionsToTxn`, `EndTxn` | Idempotent and transactional producers |
| `CreateTopics`, `DeleteTopics`, `AlterPartitionReassignments` | Admin |

```json
// Produce request → leader of orders-7
{ "acks": -1, "timeout_ms": 30000,
  "topics": [{ "name": "orders",
    "partitions": [{ "index": 7,
      "record_batch": { "producer_id": 4012, "producer_epoch": 0, "base_sequence": 120,
                        "records": [ {"key": "user-42", "value": "...", "headers": {}} ] } }] }] }

// Produce response
{ "topics": [{ "name": "orders",
    "partitions": [{ "index": 7, "error": "NONE", "base_offset": 918273 }] }] }

// Fetch request (consumer or follower)
{ "replica_id": -1, "max_wait_ms": 500, "min_bytes": 1, "isolation_level": 1,
  "topics": [{ "name": "orders", "partitions": [{ "index": 7, "fetch_offset": 918000, "max_bytes": 1048576 }] }] }
```

`min_bytes` + `max_wait_ms` give **long polling**: the broker holds the fetch until there's data or the wait expires, so idle consumers don't spin.

---

## Data model

### 1. The partition log on disk

Each partition replica is a directory of **segment files** (`.log` + `.index` + `.timeindex`), named by base offset. It's an append-only [write-ahead log](../../../advanced/03-storage-internals/02-write-ahead-log.md) that *is* the data, not a side file. Segment layout and lookup are covered in [Kafka internals](../../../advanced/04-event-driven-architecture/01-kafka-internals.md#segments-how-a-partition-lives-on-disk).

### 2. Record batch format (the unit of everything)

```
RecordBatch
 ├─ base_offset, batch_length, partition_leader_epoch
 ├─ crc                         ← detect corruption
 ├─ attributes                  ← compression codec, transactional?, control batch?
 ├─ producer_id, producer_epoch, base_sequence   ← idempotence / transactions
 ├─ first_timestamp, max_timestamp
 └─ records[]  (compressed together)
      └─ offset_delta, timestamp_delta, key, value, headers
```

The broker **stores the batch exactly as the producer compressed it** and sends the same bytes to consumers. It never decompresses per message on the hot path — that's what makes zero-copy possible.

### 3. Cluster metadata (owned by the controller quorum)

```
brokers:     broker_id → host:port, rack, alive?
topics:      topic → { partitions, config (retention, cleanup.policy, min.insync.replicas) }
partitions:  (topic, p) → { replicas: [1,4,7], leader: 4, leader_epoch: 12, isr: [4,7] }
```

Stored as an **event log** (`__cluster_metadata`) replicated by Raft among controllers; brokers replay it into memory.

### 4. Consumer offsets and producer/transaction state

```
__consumer_offsets  (compacted topic, ~50 partitions)
  key   = (group_id, topic, partition)        value = (offset, metadata, commit_ts)
  partition of the key = hash(group_id) % 50 → that partition's leader is the GROUP COORDINATOR

__transaction_state (compacted topic)
  key   = transactional_id                    value = (producer_id, epoch, state, partitions)

Per-partition producer state (in memory, snapshotted)
  producer_id → last 5 batch sequence numbers + epoch      ← dedups retried batches
```

### Which store and why

| Data | Store | Why |
|---|---|---|
| Messages | Append-only segment files on local disks (JBOD/RAID), optionally tiered to object storage | Sequential I/O, page cache, cheap deletion of whole files |
| Cluster metadata | Raft-replicated metadata log in controllers | Strong consistency for "who is leader" ([Raft & Paxos](../../../advanced/01-consensus-and-coordination/03-raft-and-paxos.md)) |
| Consumer offsets | The system's own compacted topic | Reuses replication and durability; no external DB |
| Producer/txn state | Compacted topic + in-memory snapshot | Survives failover with the partition |

Using our own log for offsets and metadata means there's **one storage engine** to make durable and fast.

---

## High-level architecture

```
   ┌────────────┐  ┌────────────┐                         ┌──────────────────────────────┐
   │ Producer A │  │ Producer B │                         │ Controller quorum (Raft) x3  │
   └─────┬──────┘  └─────┬──────┘                         │ metadata log, leader election│
         │ 1. Metadata   │                                │ broker liveness              │
         │ 2. Produce to partition leader                 └───────┬─────────────▲────────┘
         ▼               ▼                                        │ metadata    │ heartbeats
 ┌──────────────────────────────────────────────────────────────▼─────────────┴──────────┐
 │  Rack/AZ 1                     Rack/AZ 2                     Rack/AZ 3                 │
 │ ┌───────────────────┐        ┌───────────────────┐        ┌───────────────────┐        │
 │ │ Broker 1          │        │ Broker 2          │        │ Broker 3          │        │
 │ │ orders-0 LEADER   │◄─fetch─│ orders-0 follower │        │ orders-0 follower │        │
 │ │ orders-1 follower │─fetch─►│ orders-1 LEADER   │◄─fetch─│ orders-1 follower │        │
 │ │ orders-2 follower │        │ orders-2 follower │─fetch─►│ orders-2 LEADER   │        │
 │ │ __consumer_offsets│        │ (group coordinator│        │                   │        │
 │ │ page cache │ disks│       │  for "billing")   │        │                   │        │
 │ └───────────────────┘        └───────────────────┘        └───────────────────┘        │
 │                 (optional) tiered storage: old segments → S3 / GCS                     │
 └───────────────────────────────▲──────────────────────────────▲─────────────────────────┘
                                 │ 3. Fetch from offset         │ 4. Heartbeat / OffsetCommit
                     ┌───────────┴──────────────────────────────┴───────────┐
                     │ Consumer group "billing"                             │
                     │   C1 ◄── orders-0, orders-1      C2 ◄── orders-2     │
                     └──────────────────────────────────────────────────────┘
                     ┌──────────────────────────────────────────────────────┐
                     │ Consumer group "analytics" (independent offsets)     │
                     └──────────────────────────────────────────────────────┘
```

Leaders are spread evenly across brokers, and replicas of one partition sit on **different racks/AZs**, so losing a rack never loses all copies.

### Flow 1: Bootstrap and discovery

1. A client is configured with a few **bootstrap brokers** (or a DNS name) — a simple form of [service discovery](../../../advanced/05-microservices-patterns/02-service-discovery.md).
2. It sends `Metadata` to any broker; every broker has a cached copy of the cluster metadata.
3. The client learns each partition's **leader** and connects directly to it. On `NOT_LEADER_OR_FOLLOWER` errors, it refreshes metadata.

### Flow 2: Produce

1. Producer picks a partition: `hash(key) % N` if keyed ([Sharding & partitioning](../../../basics/04-databases/05-sharding-and-partitioning.md)), otherwise a sticky partition per batch.
2. It **batches** records per partition (wait up to `linger_ms` or until `batch_size`), compresses, and sends one `Produce` per broker.
3. The leader validates (CRC, producer sequence), assigns offsets, and **appends to the active segment** (page cache; fsync is left to the OS and replication by default).
4. Followers continuously `Fetch` from the leader and append the same bytes.
5. When all **in-sync replicas** have the batch, the leader advances the **high watermark** and (with `acks=all`) replies with the base offset.

### Flow 3: Consume

1. Consumer joins its group (Flow 4) and gets assigned partitions.
2. It asks the group coordinator for the last committed offsets (`OffsetFetch`), or starts from earliest/latest.
3. It long-polls `Fetch` on each partition leader. The broker serves bytes **up to the high watermark** straight from page cache via zero-copy.
4. After processing, it commits offsets (`OffsetCommit`), which the coordinator writes to `__consumer_offsets`.

### Flow 4: Consumer group membership

1. Consumer finds its **group coordinator** (`FindCoordinator` → broker leading `hash(group_id)`'s offsets partition).
2. `JoinGroup` → coordinator collects members, picks an assignment (or one member computes it), `SyncGroup` distributes it.
3. Members send **heartbeats**; a missed heartbeat or a too-long gap between polls marks a member dead → rebalance. Details on eager vs cooperative rebalancing: [Kafka internals](../../../advanced/04-event-driven-architecture/01-kafka-internals.md#consumer-groups-and-rebalancing).

### Flow 5: Broker failure

1. A broker stops heartbeating to the controller quorum.
2. The active controller marks it dead. For each partition it led, the controller picks a **new leader from the ISR**, bumps the **leader epoch**, and writes the change to the metadata log ([Leader election](../../../advanced/01-consensus-and-coordination/01-leader-election.md)).
3. Brokers apply the change; clients get errors, refresh metadata, and reconnect to the new leaders. Typical impact: a few seconds of retries.
4. When the old broker returns, it **truncates** any log suffix that wasn't committed (using leader epochs), re-fetches from the new leader, and rejoins the ISR once caught up.

### Flow 6: Cleanup

A background thread per broker deletes closed segments past `retention.ms`/`retention.bytes`, or runs the **compactor** for compacted topics. Deletion is whole-file, so it's cheap.

---

## Deep dives

### 1. Storage model: queue of messages vs partitioned log

| Option | How | Pros | Cons |
|---|---|---|---|
| **Classic queue** (RabbitMQ/SQS style): per-message state, delete on ack | Broker tracks each message's delivery/ack | Per-message ack, retries, priority, delays; easy work queues | Per-message bookkeeping limits throughput; no replay; fan-out = copy per queue |
| **Messages in a database table** | `INSERT` + `SELECT ... WHERE id > ?` | Familiar, transactional | B-tree updates and random I/O; DB becomes the bottleneck |
| **Partitioned append-only log** | Files per partition; consumers track offsets | Sequential I/O, page cache, zero-copy, cheap fan-out, replay | No per-message ack; ordering only per partition; slow message blocks its partition |
| **Single shared commit log per broker** (RocketMQ-style) + per-queue index | All partitions append to one file | Sequential writes even with many partitions | Reads less sequential; compaction/deletion more complex |

**Recommendation:** a **partitioned append-only log**. The broker becomes "dumb and fast" — it doesn't track who read what; consumers own their offsets. That single choice gives replay, cheap fan-out, and high throughput. See the [Message queues](../../../basics/06-building-blocks/05-message-queues.md) note for queue-vs-log semantics from the user's side.

Durability on a single machine: by default **don't fsync every write**. Rely on replication across machines (data in the page cache of 3 brokers in 3 AZs) and let the OS flush. Per-message fsync would cut throughput dramatically; correlated failure of all three AZs at once is the accepted risk.

### 2. Replication and the commit rule

When is a message "committed" (safe to ack and safe to show consumers)?

| Option | Rule | Replicas to tolerate f failures | Trade-off |
|---|---|---|---|
| **Leader only** (`acks=1`) | Leader wrote it | — | Fast; lose data if leader dies before followers copy |
| **All replicas, fixed set** | Every replica has it | f+1, but one slow replica blocks all writes | Durable, terrible availability |
| **Majority quorum** (Raft per partition) | > half of replicas have it ([Quorums](../../../advanced/01-consensus-and-coordination/02-quorums.md)) | **2f+1** | Tolerates slow replicas automatically; needs more copies for the same fault tolerance |
| **ISR (dynamic in-sync set)** + `min.insync.replicas` | All *currently in-sync* replicas have it; slow ones are dropped from the set | **f+1** (RF 3, min ISR 2 → survive 1 failure with no loss and no write outage) | Cheaper on disk; needs a separate consensus system (the controller) to manage ISR membership |

**Recommendation:** **ISR + `acks=all` + `min.insync.replicas=2` + RF 3**, with leader election restricted to ISR members. Data is the expensive part of a log system, so needing f+1 copies instead of 2f+1 saves a lot of disk and network. The consensus-heavy part (who's in the ISR, who's leader) is delegated to the small controller quorum. General background: [Replication](../../../basics/04-databases/04-replication.md).

**Leader epochs** fix a subtle bug: after failover, an old leader may have records the new leader never got. Each leader term has an epoch number; a returning replica asks "where did epoch 11 end?" and truncates anything after that point before re-fetching. Without epochs, replicas could silently diverge.

### 3. Who decides leadership? The controller

| Option | Pros | Cons |
|---|---|---|
| **External coordinator (ZooKeeper/etcd)** | Proven consensus, off the shelf | Two systems to run; metadata loaded from it on failover is slow at large partition counts |
| **Raft controller quorum inside the system (KRaft)** | One system; metadata is a replicated log brokers replay; fast controller failover | Must implement Raft correctly |
| **Every broker gossips, no central controller** | No single coordinator | Hard to guarantee exactly one leader per partition; split-brain risk |

**Recommendation:** a **small Raft quorum of controllers** (3 or 5) storing metadata as a log. Brokers keep a local replica of the metadata and only need deltas. Kafka made exactly this move (KRaft) and removed ZooKeeper in 4.0. Controllers run on dedicated nodes in large clusters so broker load can't delay leader elections.

Fencing matters here too: brokers that lose contact with the controller quorum must stop acting as leaders (their registration lapses), and the **leader epoch** on every request lets followers and clients reject a stale "zombie" leader.

### 4. Consumer model: pull vs push, and where offsets live

| | **Push** (broker sends to consumer) | **Pull** (consumer fetches) |
|---|---|---|
| Latency | Lowest when idle | Low with long polling |
| Slow consumer | Broker must track and throttle each one | ✅ Consumer reads at its own pace — natural [backpressure](../../../advanced/04-event-driven-architecture/05-backpressure.md) |
| Batching | Broker guesses batch size | ✅ Consumer asks for up to `max_bytes` |
| Replay / rewind | Hard | ✅ Just fetch from an older offset |

**Pull with long polling** wins for a log system.

Offset storage options:

| Where | Problem |
|---|---|
| Broker tracks per-message acks | Same bookkeeping cost as a classic queue |
| External DB / ZooKeeper | High write rate (every group commits every few seconds) overwhelms a coordination service |
| **Compacted internal topic** | ✅ Replicated, append-only, compaction keeps one record per (group, partition) |
| Consumer's own DB, same transaction as its results | ✅ Exactly-once for DB sinks; app's responsibility |

**Recommendation:** internal compacted offsets topic by default; let consumers store offsets with their own output when they need end-to-end exactly-once.

### 5. Delivery guarantees

| Guarantee | Producer side | Consumer side | Failure behaviour |
|---|---|---|---|
| **At-most-once** | `acks=0` or no retries | Commit offset **before** processing | Crash → messages skipped |
| **At-least-once** (default) | `acks=all` + retries | Commit **after** processing | Crash → messages reprocessed (duplicates) |
| **Exactly-once (effectively)** | Idempotent producer + transactions | `read_committed`, and offsets committed inside the same transaction | No loss, no duplicate *effects* within the system |

How the pieces work ([Exactly-once semantics](../../../advanced/02-distributed-transactions/05-exactly-once-semantics.md) has the details):

- **Idempotent producer:** each producer gets a `producer_id`; each batch per partition carries a sequence number. A retried batch with a sequence the leader already has is acknowledged but not appended again ([Idempotency, retries & timeouts](../../../basics/05-distributed-systems-theory/04-idempotency-retries-timeouts.md)). Out-of-order sequence → error, so retries can't reorder.
- **Transactions:** a **transaction coordinator** records which partitions a transaction touches, then writes **commit/abort markers** into each. `read_committed` consumers only read up to the "last stable offset" and skip aborted data. This makes "consume → process → produce + commit offsets" atomic.
- **Limit:** exactly-once covers data *inside* the log system. Side effects outside it (sending an email, charging a card) still need idempotent consumers keyed by message ID.

**Recommendation:** default to at-least-once with idempotent producers (cheap, on by default in modern Kafka) and idempotent consumers; use transactions for stream-processing pipelines that read and write the same cluster.

### 6. Partitions, rebalancing data, and tiered storage

- **Choosing partition count:** enough for peak throughput *and* consumer parallelism, with headroom. Increasing it later changes `hash(key) % N`, breaking per-key ordering for in-flight keys — so over-provision up front.
- **Adding brokers doesn't move data automatically.** Partitions must be **reassigned**: new replicas are created on new brokers, catch up by fetching, join the ISR, then old replicas are removed. Throttle this copy traffic so it doesn't starve production traffic.
- **Hot partitions:** one huge key overloads one partition and one consumer. Fixes: better keys, salting the key (`user-42#3`) when order across the key isn't needed, or splitting the topic ([Hot keys & hot partitions](../../../advanced/07-multi-region-and-scale/04-hot-keys-and-hot-partitions.md)).
- **Tiered storage:** keep recent segments on local disk and move closed segments to object storage. Brokers become small and fast to replace, retention can be months, and the "storage decides broker count" problem from the estimation goes away. Cost: reading old data is slower (fetch from S3).

| Retention approach | Pros | Cons |
|---|---|---|
| All local disks | Fastest reads for any offset | Broker count driven by storage; slow rebuild of a failed broker (copy TBs) |
| **Tiered (local hot + object store cold)** | Cheap long retention; fast broker replacement | Extra latency for historical reads; more moving parts |

---

## Scaling, bottlenecks & failures

| What breaks first | Symptom | Handling |
|---|---|---|
| **Disk capacity** | Brokers fill up | Retention limits, tiered storage, add brokers + reassign |
| **Slow consumers** | Consumer lag grows; old data falls out of page cache, reads hit disk and slow everyone | Alert on lag; add consumers (up to partition count); keep handlers fast; separate catch-up reads |
| **Hot partition** | One broker's disk/NIC saturated | Better keys, more partitions, rebalance leaders |
| **Broker failure** | Leaders move; ISR shrinks | Leader election from ISR in seconds; `min.insync.replicas` blocks unsafe writes; replace broker and let it re-replicate (throttled) |
| **AZ failure** | One third of replicas gone | Rack-aware placement ensures 2 copies remain; writes continue with min ISR 2 |
| **Controller failure** | Metadata changes pause | Raft elects a new controller from the quorum; data path keeps working meanwhile |
| **Rebalance storms** | Consumers repeatedly stop | Cooperative rebalancing, static membership, fast poll loops |
| **Too many partitions** | Slow elections, memory, file handles | Cap partitions per broker; consolidate tiny topics |
| **Producer bursts** | Request queue grows, latency spikes | Per-client quotas (bytes/s), producer buffer limits → producer blocks (backpressure) |

**Multi-region:** don't stretch one cluster's synchronous replication across distant regions (every `acks=all` write would pay cross-region latency). Run a **cluster per region** and **mirror** topics asynchronously (MirrorMaker 2 / cluster linking) for [geo-replication](../../../advanced/07-multi-region-and-scale/01-geo-replication.md) and [disaster recovery](../../../advanced/07-multi-region-and-scale/03-disaster-recovery-rpo-rto.md). Offsets differ between clusters, so consumers failing over need offset translation; the async lag is your RPO.

---

## Trade-offs summary

| Decision | Chosen | Gave up |
|---|---|---|
| Storage model | Partitioned append-only log, consumers track offsets | Per-message acks, priorities, delayed messages of classic queues |
| Ordering | Per partition only | Global ordering (would cap throughput at one partition) |
| Durability | Replication across AZs, no fsync per write | Protection against all replicas losing power at once |
| Commit rule | ISR + `acks=all` + min ISR 2 | Writes stall if fewer than 2 replicas in sync (consistency over availability) |
| Metadata | Raft controller quorum | Simplicity of an off-the-shelf ZooKeeper |
| Consumption | Pull with long polling | Slightly higher latency than push when idle |
| Offsets | Internal compacted topic | Per-message visibility of "who processed what" |
| Delivery default | At-least-once + idempotent producer | Exactly-once by default (transactions cost latency) |
| Batching | `linger_ms` few ms | A few ms of latency for much higher throughput |
| Multi-region | Async mirroring between clusters | Zero-RPO cross-region durability |

---

## Interview checklist

- Clarify: throughput, message size, retention, ordering needs, delivery guarantee, fan-out.
- Estimate ingress, replication traffic, egress (fan-out) and storage × RF; note storage often sizes the cluster.
- Core abstraction: **topic → partitions → append-only log with offsets**; consumers own their position.
- Partitioning by key gives per-key ordering; partition count = max parallelism; adding partitions breaks key mapping.
- Segments on disk; sequential I/O, page cache, zero-copy, batching + compression.
- Replication: leader/followers, **ISR**, high watermark, `acks=all` + `min.insync.replicas=2`, RF 3, rack-aware placement.
- Compare ISR (f+1) vs majority quorum (2f+1).
- Controller via Raft quorum (KRaft); leader epochs to truncate divergent logs and fence zombies.
- Consumer groups, coordinator, heartbeats, rebalancing; offsets in a compacted topic.
- Pull + long polling, and why it gives natural backpressure.
- Delivery semantics: commit before/after processing; idempotent producer (PID + sequence); transactions + `read_committed`; side effects still need idempotent consumers.
- Retention vs compaction; tiered storage.
- Failure walkthrough: broker dies → new leader from ISR → clients refresh metadata.
- Multi-region: one cluster per region + async mirroring.
