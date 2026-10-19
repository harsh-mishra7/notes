# Kafka Internals

## Brief

**Kafka is a distributed, replicated, append-only log: producers append records to the end, and consumers read forward from whatever position they choose.**

The basics note on [Message Queues](../../basics/06-building-blocks/05-message-queues.md) treats Kafka as a black box: topics, consumer groups, ordering per partition, replay. This note opens the box. How is a topic stored on disk? How does Kafka avoid losing data when a broker dies? What happens when a consumer joins a group? And how does a system that writes everything to disk push millions of messages per second?

Nearly every Kafka interview question is really one of these: **partitions** (scaling and ordering), **replication** (durability), **consumer groups** (parallel reads), or **the log on disk** (speed and retention).

---

## The problem it solves

A traditional broker (RabbitMQ, SQS) deletes a message once it is acked. That is fine for jobs, but painful for events:

- The analytics team wants to **re-read** last week's orders after fixing a bug. Gone.
- A new service launches and wants **all historical** `order_placed` events. Gone.
- Ten different services want the same stream. The broker must **copy** each message into ten queues.

Kafka flips the model. A message is **not deleted when read**. It sits in a log for a retention period (or forever), and each consumer just remembers **how far it has read** (its offset). Ten consumers reading the same data costs almost nothing extra, and rewinding is just "set my offset back".

---

## The analogy that makes it click

**Kafka is a set of notebooks where people only ever write on the next blank line.**

- Each **topic** is a shelf of notebooks. Each **partition** is one notebook. Lines are numbered 0, 1, 2, ... (the **offset**).
- Writers (producers) only ever add to the **end** of a notebook. Nobody erases or edits a line.
- Readers (consumers) each keep their own **bookmark**. Two readers can be on different pages of the same notebook without bothering each other.
- Every notebook has **photocopies** kept by other librarians (replicas), so if one librarian's desk burns down, a copy takes over.
- Old filled-up pages are thrown away after 7 days (**retention**), or the notebook is periodically rewritten keeping only the latest line for each name (**compaction**).

---

## The vocabulary

| Term | Meaning |
|---|---|
| **Broker** | A Kafka server. A cluster has many brokers. |
| **Topic** | A named stream of records, e.g. `orders`. |
| **Partition** | One ordered, append-only log. A topic is split into N partitions spread across brokers. |
| **Offset** | The position of a record inside a partition (0, 1, 2, ...). Unique only *within* that partition. |
| **Segment** | A partition is stored as several files on disk; each file is a segment. |
| **Replica** | A copy of a partition on another broker. One is the **leader**, the rest are **followers**. |
| **ISR** (In-Sync Replicas) | Replicas that are caught up with the leader. |
| **High watermark** | The last offset copied to all ISR. Consumers can only read up to here. |
| **Consumer group** | A set of consumers that split a topic's partitions among themselves. |
| **Controller** | The broker(s) managing cluster metadata: who leads which partition, who is alive. |

---

## Topics, partitions, and offsets

```
Topic "orders" with 3 partitions

Partition 0:  [0][1][2][3][4][5][6]  ◄── new records appended here
Partition 1:  [0][1][2][3]          ◄──
Partition 2:  [0][1][2][3][4]       ◄──

Producer picks the partition:
  - record has a key  → partition = hash(key) % numPartitions  (same key → same partition → ordered)
  - no key            → spread across partitions (sticky batching in modern clients)
```

Key points:

- **Ordering is per partition only.** Records in partition 0 and partition 1 have no order relative to each other.
- **The partition count is the unit of parallelism.** 12 partitions means at most 12 consumers in one group can read in parallel.
- **Adding partitions later changes `hash(key) % N`**, so a key may start landing in a different partition and lose ordering with its older records. Pick a generous count up front. (Same problem as in [Consistent Hashing](../../basics/05-distributed-systems-theory/03-consistent-hashing.md).)
- A key that gets huge traffic overloads one partition — see [Hot Keys and Hot Partitions](../07-multi-region-and-scale/04-hot-keys-and-hot-partitions.md).

---

## Segments: how a partition lives on disk

A partition is a directory. Inside, the log is split into **segment** files. Only the newest one (the **active segment**) is written to.

```
/var/kafka-logs/orders-0/
   00000000000000000000.log        ◄ records with offsets 0 .. 4,999      (closed)
   00000000000000000000.index      ◄ offset → byte position in .log
   00000000000000000000.timeindex  ◄ timestamp → offset
   00000000000000005000.log        ◄ records from offset 5,000 onward      (active)
   00000000000000005000.index
   00000000000000005000.timeindex
```

- The file name is the **base offset** of the first record in the segment.
- To find offset 5,123: pick the segment whose base offset is the largest ≤ 5,123 (binary search on file names), then use its sparse `.index` to jump near the byte position, then scan forward a little.
- A segment rolls (closes, new one opens) when it hits a size (`log.segment.bytes`, default 1 GB) or age limit.
- **Why segments?** Deleting old data becomes "delete a whole file" — cheap. No rewriting a giant file.

---

## Replication: leader, followers, ISR

Every partition has a **replication factor** (commonly 3). One replica is the **leader**; producers write to it and consumers normally read from it. Followers continuously **fetch** from the leader, just like consumers do.

```
Partition orders-0, replication factor 3

        Producer
           │ write
           ▼
   ┌──────────────┐  fetch   ┌──────────────┐
   │ Broker 1     │◄─────────│ Broker 2     │
   │ LEADER       │          │ follower     │
   │ [0..105]     │◄───┐     │ [0..105]  ✅ │  in ISR
   └──────────────┘    │     └──────────────┘
                       │ fetch
                 ┌──────────────┐
                 │ Broker 3     │
                 │ follower     │
                 │ [0..80]   ❌ │  fell behind → removed from ISR
                 └──────────────┘
```

- A follower stays in the **ISR** as long as it has caught up within `replica.lag.time.max.ms` (30 s by default in recent versions). Slow or dead followers get dropped; they rejoin once caught up.
- The **high watermark** is the highest offset that all ISR members have. Consumers only see records up to the high watermark, so they never read something that could vanish on failover.
- If the leader dies, the controller promotes a replica **from the ISR** to be the new leader. Since ISR members have everything up to the high watermark, no acknowledged data is lost.
- `unclean.leader.election.enable=false` (the default) forbids promoting an out-of-sync replica. Turning it on trades **data loss** for **availability**: a classic [CAP](../../basics/05-distributed-systems-theory/01-cap-theorem.md) choice.

### acks and min.insync.replicas

The producer chooses how much confirmation it wants:

| `acks` | Leader replies when... | Risk |
|---|---|---|
| `0` | Never waits | Lost if anything fails. Fastest. |
| `1` | Leader wrote it to its own log | Lost if leader dies before followers copy it |
| `all` (`-1`) | **Every replica currently in the ISR** has it | Safest. Default since Kafka 3.0. |

The catch: if the ISR shrinks to just the leader, `acks=all` means "the leader has it", which is no better than `acks=1`. That's what **`min.insync.replicas`** fixes:

```
replication.factor = 3, min.insync.replicas = 2, acks = all

ISR = {1, 2, 3}  → write OK, needs 3 copies
ISR = {1, 2}     → write OK, 2 copies is enough
ISR = {1}        → write REJECTED (NotEnoughReplicas) ❌  — refuse rather than risk loss
```

**The standard durable setup: RF=3, `min.insync.replicas=2`, `acks=all`.** You survive one broker failure with no data loss and no write outage.

---

## Consumer groups and rebalancing

Within a **consumer group**, each partition is assigned to **exactly one** consumer. Different groups are completely independent and each get every record.

```
Topic with 4 partitions

Group "billing" (2 consumers)           Group "analytics" (4 consumers)
  C1 ◄── P0, P1                           A1 ◄── P0
  C2 ◄── P2, P3                           A2 ◄── P1
                                          A3 ◄── P2
                                          A4 ◄── P3
                                          A5 ◄── (idle — more consumers than partitions)
```

**Offsets** for each group are committed to an internal compacted topic, `__consumer_offsets`. When a consumer restarts, it resumes from the last committed offset. Commit *after* processing for at-least-once; commit *before* for at-most-once.

**Rebalancing** happens when a consumer joins, leaves, or is considered dead (missed heartbeats, or took longer than `max.poll.interval.ms` between polls). One broker acts as the **group coordinator** and the partitions are reassigned.

| Rebalance style | What happens | Pain |
|---|---|---|
| **Eager** (old default) | Everyone gives up *all* partitions, then gets a new assignment | Whole group stops ("stop the world") |
| **Cooperative / incremental** (`CooperativeStickyAssignor`) | Only the partitions that need to move are revoked | Others keep working |
| **Static membership** (`group.instance.id`) | A restarting consumer keeps its identity, so a quick bounce doesn't trigger a rebalance | Good for rolling deploys |

Kafka 4.0 also made a new consumer group protocol (KIP-848) generally available, which moves assignment logic to the broker and makes rebalances incremental by design.

**Common bug:** a slow handler (e.g. a 10-minute batch job per poll) exceeds `max.poll.interval.ms`, the consumer gets kicked out, its partitions move, and the same records get reprocessed by someone else. A rebalance loop follows.

---

## Retention vs log compaction

Kafka never deletes on read. It cleans up based on a per-topic `cleanup.policy`:

| | **Delete (retention)** | **Compact** |
|---|---|---|
| Rule | Drop whole segments older than `retention.ms` (default 7 days) or beyond `retention.bytes` | Keep at least the **latest record for each key**; older values for the same key are removed |
| Good for | Event streams, logs, clickstreams | "Current state" tables: user profiles, config, `__consumer_offsets` |
| Deleting a key | Happens by age | Write a **tombstone** (key with `null` value) |

```
Compaction (closed segments only):

before:  k1=A  k2=B  k1=C  k3=D  k2=null  k1=E
after:   k3=D  k1=E          (k2 removed by tombstone, after a delay)
```

A compacted topic is how Kafka Streams backs up state stores and how [Change Data Capture](../02-distributed-transactions/04-change-data-capture.md) topics stay small while still letting a new consumer rebuild the full table. You can also combine both policies (`compact,delete`).

---

## KRaft: goodbye ZooKeeper

Kafka used to depend on a separate **ZooKeeper** cluster to store metadata (brokers, topics, partition leaders) and to elect the controller.

```
OLD                                    NEW (KRaft)
┌──────────────┐                       ┌──────────────────────────────┐
│ ZooKeeper x3 │ ◄── metadata          │ Controller quorum (Raft) x3  │
└──────┬───────┘                       │ metadata log:                │
       │                               │   __cluster_metadata topic   │
┌──────▼───────┐                       └──────────────┬───────────────┘
│ Controller   │ (one broker)                         │ brokers replicate
│ Brokers ...  │                                      ▼ the metadata log
└──────────────┘                       ┌──────────────────────────────┐
                                       │ Brokers ...                  │
                                       └──────────────────────────────┘
```

Why the change (KIP-500):

- **One system to run** instead of two.
- Metadata is itself a **replicated log**, managed with [Raft](../01-consensus-and-coordination/03-raft-and-paxos.md). Brokers just replay it, so a new controller doesn't have to reload everything from ZooKeeper.
- **Faster failover** and support for far more partitions per cluster.

KRaft became production-ready in Kafka 3.3, and **Kafka 4.0 removed ZooKeeper support entirely.**

---

## Why Kafka is so fast

It writes everything to disk, yet handles millions of records per second. Four tricks:

| Trick | What it means | Why it helps |
|---|---|---|
| **Sequential I/O** | Only appends to the end of files; consumers read forward | Sequential disk access is far faster than random, even on HDDs. No B-tree updates. |
| **OS page cache** | Kafka doesn't keep its own big in-memory cache; it relies on the Linux page cache | Recent data is served from RAM. No double caching, no huge JVM heap, survives a broker process restart. |
| **Zero-copy** (`sendfile`) | The kernel sends file bytes straight from page cache to the network socket | Skips copying data into the application and back. (Doesn't apply when TLS encryption happens in the JVM.) |
| **Batching + compression** | Producers group records into batches, compress the whole batch; broker stores it compressed; consumer decompresses | Fewer network round trips, fewer disk writes, better compression ratio. |

```
Normal read-and-send:                     Zero-copy:
disk → kernel buffer → app buffer         disk → page cache ──────────► NIC
     → socket buffer → NIC                (no trip through user space)
```

Plus **partitioning** spreads load across brokers and disks, and the broker does very little per message (no per-message acks, no routing logic) — consumers track their own offsets.

---

## Where it's used

| System | How it uses Kafka |
|---|---|
| **LinkedIn** (where Kafka was created) | Activity streams, metrics, and data pipelines between services |
| **Uber, Netflix** | Large-scale event pipelines feeding real-time analytics and stream processing |
| **Kafka Streams / Flink** | Read and write Kafka topics; state backed up to compacted changelog topics. See [Stream Processing](04-stream-processing.md). |
| **Debezium (CDC)** | Turns database change logs into Kafka topics |
| **Event-sourced systems** | Kafka as the event log or as the bus feeding projections. See [Event Sourcing](02-event-sourcing.md). |

---

## Gotchas

- **Ordering is only per partition.** Need ordering per user? Key by `user_id`.
- **Changing partition count breaks key → partition mapping.** Over-provision at the start.
- **`acks=all` without `min.insync.replicas ≥ 2` is weaker than it looks.**
- **Too many partitions** costs memory, file handles, and slower leader elections. Thousands per broker is fine; don't create one per user.
- **Slow consumers trigger rebalances.** Keep poll loops fast or raise `max.poll.interval.ms`.
- **Delivery is at-least-once by default.** Use idempotent producers and transactions for [Exactly-Once Semantics](../02-distributed-transactions/05-exactly-once-semantics.md), and idempotent consumers regardless.
- **Consumer lag** is the key health metric. See [Backpressure](05-backpressure.md).
