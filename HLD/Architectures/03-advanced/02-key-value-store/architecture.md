# Key-Value Store (Dynamo-style) — Architecture

## Brief

**A distributed key-value store is a giant hash map spread across hundreds of machines: `put(key, value)` and `get(key)`, nothing more.**

The Dynamo-style design (Amazon's Dynamo paper, Cassandra, Riak, ScyllaDB) is **leaderless**: every replica can accept reads and writes, there is no master to fail over, and the system stays **always writable** even when nodes or links fail. The price is that replicas can briefly disagree, so the design is mostly about detecting and repairing that disagreement.

---

## The analogy that makes it click

**It's a chain of libraries that keep photocopies of every book in three branches.**

- Each book (key) is assigned to a branch by a fixed rule on a circular map (consistent hashing), and photocopies sit in the next two branches clockwise (replication, N = 3).
- To **store** a new edition, you hand it to any branch's front desk (the coordinator), which phones the three branches. Once **two** confirm (W = 2), you're told "saved."
- To **read**, the desk phones the branches and waits for **two** answers (R = 2). Because 2 + 2 > 3, at least one of them has the newest edition.
- If a branch is closed for renovation, a neighbouring branch holds the copy with a sticky note "give this to branch C when it reopens" (hinted handoff).
- At night, branches compare their catalogues and fix differences (anti-entropy with Merkle trees).
- Branch managers gossip with each other to know who is open — nobody is in charge.

---

## Requirements

### Functional

| Requirement | Notes |
|---|---|
| `put(key, value)` | Value is an opaque blob, up to ~1 MB |
| `get(key)` | Returns the value — or several conflicting versions, if they exist |
| `delete(key)` | Implemented as a write of a tombstone |
| Tunable consistency | Caller can choose per request how many replicas must answer |
| Optional TTL | Keys can expire |

### Non-functional

| Requirement | Target |
|---|---|
| **Availability** | Always writable — accept writes during node and network failures (AP in [CAP](../../../basics/05-distributed-systems-theory/01-cap-theorem.md)) |
| **Latency** | p99 < 10 ms for get/put inside one region |
| **Scalability** | Add nodes to grow linearly; no single coordinator |
| **Durability** | No acknowledged write lost if fewer than W nodes die |
| **Consistency** | [Eventual](../../../basics/05-distributed-systems-theory/02-consistency-models.md) by default; read-your-writes possible via quorum settings |
| **Operability** | Nodes join/leave without downtime; minimal data moved |

**Out of scope:** range scans across keys, secondary indexes, multi-key transactions.

---

## Back-of-the-envelope estimation

Assumptions (all estimates, for a large internal platform):

- **10 billion keys** stored
- Average key 50 B, average value 1 KB → ~1 KB per entry
- **1 million QPS** at peak, 80% reads / 20% writes
- Replication factor **N = 3**

**Storage**

```
10 B keys × 1 KB              = 10 TB of raw data
× 3 replicas                  = 30 TB
× ~1.5 LSM overhead (SSTables awaiting compaction, tombstones, indexes)
                              ≈ 45 TB on disk
Per node: 2 TB usable SSD      → ~23 nodes for capacity alone
```

**Throughput**

```
Reads:  800k QPS — each quorum read touches R = 2 replicas → 1.6M replica reads/s
Writes: 200k QPS — every write goes to all N = 3 replicas   → 600k replica writes/s
Assume one node comfortably handles ~20k replica ops/s
(2.2M) / 20k ≈ 110 nodes for throughput
```

Throughput, not storage, drives the cluster size here: **~110–150 nodes** with headroom. That's a common pattern — KV stores are usually sized by ops/sec.

**Bandwidth**

```
200k writes/s × 1 KB × 3 replicas ≈ 600 MB/s of replication traffic cluster-wide
Spread over ~120 nodes ≈ 5 MB/s per node — easy for 10 Gbps NICs
```

---

## API design

A thin client library (or a REST/gRPC front end) exposes:

```
put(key, value, context, options) -> ack
get(key, options)                  -> [ (value, context), ... ]
delete(key, context, options)      -> ack
```

`context` is opaque to the caller — it carries the **vector clock** of the version the client last read, so the store knows which version this write is replacing.

**Write**

```http
PUT /v1/kv/cart:user42
X-Consistency: QUORUM          # ONE | QUORUM | ALL  (sets W)
X-Context: eyJ2YyI6W1siQSIsM11dfQ==   # vector clock from the last read
Content-Type: application/octet-stream

<bytes>

→ 200 OK
  X-Context: eyJ2YyI6W1siQSIsNF1dfQ==
```

**Read**

```http
GET /v1/kv/cart:user42
X-Consistency: QUORUM          # sets R

→ 200 OK                       (single version)
→ 300 Multiple Choices         (siblings — client must merge and write back)
  [
    {"value": "<b64>", "context": "...[A:3]"},
    {"value": "<b64>", "context": "...[A:2,B:1]"}
  ]
```

| Consistency level | Write waits for | Read waits for | Use when |
|---|---|---|---|
| `ONE` | 1 replica | 1 replica | Lowest latency; stale reads OK (metrics, sessions) |
| `QUORUM` | ⌊N/2⌋+1 | ⌊N/2⌋+1 | Default — R + W > N, reads see latest acked write |
| `ALL` | all N | all N | Rare; one dead node blocks the request |

The rule from [quorums](../../../advanced/01-consensus-and-coordination/02-quorums.md): **R + W > N** guarantees the read set and the write set overlap in at least one node.

---

## Data model

There are no tables — just keys. What matters is what each node stores **per key**:

```
key          : "cart:user42"
value        : <opaque bytes>
vector clock : [(A, 3), (B, 1)]        ← which node coordinated how many updates
timestamp    : 1792512000123           ← wall clock, for LWW mode and TTL
tombstone    : false                   ← true = deleted, kept until GC
ttl          : null
```

| Piece of state | Where it lives | Why |
|---|---|---|
| Key/value data | **LSM tree** per node (memtable + SSTables) | Write-heavy workload; sequential writes. See [B-trees vs LSM trees](../../../advanced/03-storage-internals/01-b-trees-vs-lsm-trees.md) |
| Durability before flush | **Commit log** ([WAL](../../../advanced/03-storage-internals/02-write-ahead-log.md)) | Memtable is in RAM; replay the log after a crash |
| "Is key in this SSTable?" | **Bloom filter** per SSTable ([note](../../../advanced/03-storage-internals/03-bloom-filters.md)) | Skip disk reads for SSTables that can't have the key |
| Ring membership & token ownership | Gossiped to every node | No central metadata service to fail |
| Hints for down nodes | Local hint store on the coordinator | Replayed when the target comes back |
| Merkle tree per key range | Built on demand during repair | Cheap comparison of replicas |

---

## High-level architecture

```
                         ┌──────────────────────────┐
   Client app ─────────► │  Client library / router │  (knows ring via gossip
                         │  (token-aware)           │   or a seed node)
                         └────────────┬─────────────┘
                                      │ picks a coordinator
                                      ▼
            ┌──────────────── Hash ring (consistent hashing, vnodes) ───────────────┐
            │                                                                       │
            │           ┌─────────┐                         ┌─────────┐             │
            │      ┌───►│ Node A  │◄──── gossip ──────────► │ Node B  │◄───┐        │
            │      │    └─────────┘                         └─────────┘    │        │
            │      │         ▲   key "cart:user42" hashes here →           │        │
            │   gossip       │   preference list = [B, C, D]            gossip      │
            │      │    ┌─────────┐                         ┌─────────┐    │        │
            │      └───►│ Node F  │                         │ Node C  │◄───┘        │
            │           └─────────┘                         └─────────┘             │
            │           ┌─────────┐                         ┌─────────┐             │
            │           │ Node E  │◄──── gossip ──────────► │ Node D  │             │
            │           └─────────┘                         └─────────┘             │
            └───────────────────────────────────────────────────────────────────────┘

   Inside every node (identical, no special roles):
   ┌───────────────────────────────────────────────────────────────┐
   │ Request coordinator │ Gossip + failure detector │ Hint store  │
   │───────────────────────────────────────────────────────────────│
   │ Storage engine: commit log → memtable → SSTables (+ bloom)    │
   │ Anti-entropy: Merkle trees per range │ Compaction             │
   └───────────────────────────────────────────────────────────────┘
```

### Flow 1 — Write (`put`, W = 2, N = 3)

1. Client hashes the key and sends the request to a node in its **preference list** (token-aware client) — or to any node, which forwards.
2. That node becomes the **coordinator**. It increments its own entry in the key's vector clock.
3. Coordinator sends the write to all N = 3 replicas in the preference list (B, C, D) in parallel.
4. Each replica appends to its commit log, inserts into its memtable, and acks.
5. As soon as **W = 2** acks arrive, the coordinator returns success. The third replica finishes in the background.
6. If a replica is down, the coordinator writes to the next healthy node on the ring with a **hint** (sloppy quorum + hinted handoff).

### Flow 2 — Read (`get`, R = 2)

1. Coordinator sends the read to replicas (often all N, using the first R responses; or R plus a "digest" request).
2. Waits for **R = 2** responses.
3. Compares vector clocks:
   - One version dominates the other → return the newest.
   - Versions are concurrent → return **all siblings** with their merged context.
4. If any replica returned an older version, the coordinator pushes the newest to it (**read repair**).

### Flow 3 — Node joins

1. New node picks (or is assigned) tokens/vnodes on the ring.
2. It announces itself via [gossip](../../../advanced/01-consensus-and-coordination/05-gossip-and-failure-detection.md).
3. Nodes that previously owned those ranges **stream** the data to it.
4. Once streaming finishes, it starts serving those ranges. Only ~1/N_nodes of the data moves.

---

## Deep dives

### 1. Partitioning — how keys map to nodes

| Option | How it works | Problem |
|---|---|---|
| `hash(key) % num_nodes` | Simple modulo | Adding one node remaps almost every key ❌ |
| Range partitioning | Key ranges per node | Hot ranges; needs a coordinator for splits |
| **Consistent hashing** | Nodes and keys on a ring; key goes to next node clockwise | One node per position → uneven load |
| **Consistent hashing + virtual nodes** ✅ | Each physical node owns many (e.g. 100–256) small ring positions | Slightly bigger membership metadata |

**Recommendation:** [consistent hashing](../../../basics/05-distributed-systems-theory/03-consistent-hashing.md) with **vnodes**. Vnodes spread a failed node's load across many peers instead of dumping it on one neighbour, and let you give a beefier machine more vnodes.

The **preference list** for a key = the first N *distinct physical* nodes clockwise from its hash (skip vnodes belonging to a node already picked). In multi-rack/multi-AZ deployments, also pick replicas from different racks/AZs.

### 2. Replication and quorum tuning

Every key is stored on N nodes ([replication](../../../basics/04-databases/04-replication.md), leaderless flavour). The knobs:

| Setting (N = 3) | Read latency | Write latency | Consistency | Survives |
|---|---|---|---|---|
| W=1, R=1 | Fastest | Fastest | Stale reads likely | Writes with 2 nodes down |
| **W=2, R=2** ✅ | Medium | Medium | R+W>N — sees latest acked write (barring sloppy quorum) | 1 node down for both |
| W=3, R=1 | Fastest reads | Slow, fragile writes | Strong-ish | Writes fail if any node down |
| W=1, R=3 | Slow reads | Fastest writes | Strong-ish | Reads fail if any node down |

**Caveat interviewers like:** with **sloppy quorums**, the W acks may come from fallback nodes outside the preference list, so R + W > N no longer strictly guarantees overlap. Dynamo trades that guarantee for write availability. If you need true read-your-writes, use strict quorums (Cassandra's default behaviour) and accept that writes fail when too few home replicas are up.

**Recommendation:** N=3, W=2, R=2 as default, overridable per request.

### 3. Conflict detection and resolution

Leaderless + always-writable means two clients can update the same key on different replicas at the same time. How do we decide what's "latest"?

| Option | How | Pros | Cons |
|---|---|---|---|
| **Last-write-wins (LWW)** | Highest timestamp wins | Simple, no siblings | Clock skew silently **drops writes** ❌ |
| **Vector clocks** ✅ (Dynamo, Riak) | Per-key list of (node, counter); compare to tell "newer" from "concurrent" | Never silently loses a concurrent write | Client must merge siblings; clocks grow |
| **CRDTs** | Data types that merge automatically (counters, sets) | No app merge code | Only works for specific data shapes |

How vector clocks tell the cases apart (see [time & clocks](../../../advanced/01-consensus-and-coordination/06-time-and-clocks.md)):

```
v1 [A:1]                 written via node A
v2 [A:2]                 updated via A        → v2 descends from v1 → v1 discarded
v3 [A:2, B:1]            updated via B from v2
v4 [A:3]                 updated via A from v2 (concurrently with v3)

v3 vs v4: neither dominates (B:1 > B:0 but A:2 < A:3) → CONFLICT → siblings
Client reads both, merges (e.g. union of shopping-cart items),
writes back with context [A:3, B:1] → the coordinator bumps its own counter
→ e.g. [A:4, B:1], which dominates both siblings
```

**Recommendation:** vector clocks with client-side merge for data where losing a write matters (Dynamo's shopping cart); offer LWW as an opt-in mode for data where "latest wins" is fine. Cap vector clock size by trimming the oldest entries (Dynamo did this), accepting rare false conflicts.

### 4. Handling failures — temporary vs permanent

| Mechanism | Handles | How |
|---|---|---|
| **Sloppy quorum + hinted handoff** | Node down for seconds–hours | Write goes to the next healthy node with a hint; delivered when the owner returns |
| **Read repair** | Stale replica noticed during a read | Coordinator pushes the newest version to laggards |
| **Anti-entropy with Merkle trees** | Long outages, lost hints, silent divergence | Replicas compare hash trees of each key range, sync only differing leaves |
| **Replace node / rebuild** | Permanent failure | Remove from ring; neighbours stream its ranges to a replacement |

Merkle trees in one picture:

```
           root hash             Compare roots. Same → whole range in sync, done.
          /         \            Different → descend into children,
      h(0-50)     h(51-100)      only following the branches that differ.
      /    \        /    \
    ...    ...    ...    ...     Leaves = hash of a small bucket of keys.
                                 Transfer only differing buckets.
```

Without Merkle trees you'd have to ship and compare every key; with them, comparing two replicas that differ in 10 keys costs roughly O(log n) hash exchanges per differing bucket.

**Failure detection** is done by [gossip](../../../advanced/01-consensus-and-coordination/05-gossip-and-failure-detection.md): each node periodically exchanges heartbeat tables with a few random peers; a phi-accrual (suspicion-level) detector marks nodes down locally. No master decides — each coordinator just routes around nodes it thinks are dead.

**Deletes are tricky:** a delete must be a **tombstone**, not an erase. If you erase on two replicas while the third is down, anti-entropy will later "resurrect" the key from the third. Tombstones are kept for a grace period (e.g. 10 days, longer than any expected outage) and then compacted away.

### 5. The per-node storage engine

Workload: lots of small writes, point reads. Choice:

| Engine | Write path | Read path | Fit |
|---|---|---|---|
| B-tree | In-place page updates (random I/O) | One tree lookup | Better for read-heavy, range queries |
| **LSM tree** ✅ | Append to commit log + memtable; flush sorted SSTables | Check memtable, then SSTables newest→oldest, skipping via bloom filters | Great for write-heavy |

```
put ──► commit log (fsync/batched) ──► memtable (RAM, sorted)
                                            │ full (~64–256 MB)
                                            ▼
                                   flush → SSTable L0 (immutable)
                                            │ background compaction
                                            ▼
                                   merged, deduplicated SSTables

get ──► memtable? ──► bloom filter says "maybe" ──► SSTable index ──► disk
```

**Recommendation:** LSM tree with a [WAL](../../../advanced/03-storage-internals/02-write-ahead-log.md) and a [bloom filter](../../../advanced/03-storage-internals/03-bloom-filters.md) per SSTable. Tune compaction strategy (size-tiered for write-heavy, leveled for read-heavy).

---

## Scaling, bottlenecks & failures

| What breaks | Symptom | Handling |
|---|---|---|
| **Hot key** (a viral item) | One replica set at 100% CPU | Client-side caching, key salting/splitting, read from any replica with R=1. See [hot keys](../../../advanced/07-multi-region-and-scale/04-hot-keys-and-hot-partitions.md) |
| **Node crash** | Requests to it time out | Coordinators route around it; hinted handoff; repair on return |
| **Slow node (gray failure)** | p99 spikes | Send reads to all N, use the fastest R ("speculative" reads); token-aware clients prefer low-latency replicas |
| **Adding capacity** | Data must move | Vnodes stream small ranges from many peers in parallel; throttle streaming. See [sharding](../../../basics/04-databases/05-sharding-and-partitioning.md) |
| **Compaction storms** | Disk I/O saturated, read latency spikes | Throttle compaction, leave disk headroom (~50% free for size-tiered) |
| **Network partition** | Two sides both accept writes | That's by design (AP); vector clocks surface conflicts after heal |
| **Hint store fills** | Long outage | Cap hints per node/time; fall back to Merkle repair |
| **Tombstone buildup** | Reads scan thousands of tombstones | Avoid delete-heavy queue-like patterns; tune GC grace |
| **Whole datacenter loss** | Region down | Replicate across DCs (e.g. N=3 per DC), `LOCAL_QUORUM` for latency. See [active-active](../../../advanced/07-multi-region-and-scale/02-active-active-vs-active-passive.md) and [DR](../../../advanced/07-multi-region-and-scale/03-disaster-recovery-rpo-rto.md) |

**Multi-region:** each DC holds a full replica set. Writes use `LOCAL_QUORUM` (wait for a quorum in the local DC only) and replicate asynchronously across regions. Cross-region conflicts are resolved by the same vector clock / LWW mechanism. Snapshots of SSTables to object storage give point-in-time backups.

**When not to use this design:** if you need linearizable reads, compare-and-set, or transactions (e.g. config, locks, leader election), use a leader-based store built on [Raft/Paxos](../../../advanced/01-consensus-and-coordination/03-raft-and-paxos.md) like etcd, ZooKeeper or Spanner. See [leader election](../../../advanced/01-consensus-and-coordination/01-leader-election.md) for the leader-based alternative.

---

## Trade-offs summary

| Decision | Chosen | Gave up |
|---|---|---|
| Leader vs leaderless | Leaderless | Linearizability, simple conflict-free writes |
| CAP stance | AP — always writable | Strong consistency during partitions |
| Partitioning | Consistent hashing + vnodes | Efficient range scans across keys |
| Quorum | N=3, W=2, R=2 tunable | Some latency vs W=1/R=1 |
| Sloppy quorum | Write availability during failures | Strict R+W>N overlap guarantee |
| Conflict handling | Vector clocks + client merge | Simplicity; clients must handle siblings |
| Storage engine | LSM tree | Read amplification, compaction overhead |
| Membership | Gossip | Instant, globally-agreed view of the cluster |
| Deletes | Tombstones with grace period | Disk space and read cost until GC |

---

## Interview checklist

- Clarify: value size, read/write ratio, consistency needs, single vs multi-region.
- State CAP stance up front: AP, eventually consistent, tunable per request.
- Partition with **consistent hashing + virtual nodes**; explain the preference list.
- Replicate to **N**, explain **R + W > N** and show the N/R/W table.
- Explain **coordinator** role — any node can be one; no master.
- Conflicts: why LWW loses data under clock skew; how **vector clocks** detect concurrency; siblings + client merge.
- Failures: **sloppy quorum + hinted handoff** (temporary), **read repair**, **Merkle-tree anti-entropy** (permanent).
- **Gossip** for membership and failure detection.
- Node internals: **commit log → memtable → SSTables**, bloom filters, compaction.
- Deletes need **tombstones**.
- Mention hot keys, multi-DC `LOCAL_QUORUM`, and when you'd pick a Raft-based store instead.
