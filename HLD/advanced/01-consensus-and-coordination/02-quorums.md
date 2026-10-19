# Quorums

## Brief

**A quorum is the minimum number of nodes that must take part in a read or write for the operation to count, chosen so that any two operations are guaranteed to overlap on at least one node.**

When data is copied to N replicas, you don't want to wait for *all* N on every request — one slow or dead node would stall everything. But if you wait for only *one*, a read might hit a replica that never saw the latest write.

Quorums sit in between: wait for "enough" nodes. Pick the numbers right (**R + W > N**) and every read is guaranteed to touch at least one node that has the latest write.

---

## The problem it solves: replicas disagree

You store a user's profile on 3 replicas. A write updates the name to "Bob". One replica is down during the write.

```
Write name="Bob", wait for ONLY 1 ack (W=1):

  Replica 1: Bob    ✅ ack
  Replica 2: Alice  (write still in flight)
  Replica 3: Alice  (down)

Read, ask ONLY 1 replica (R=1):

  Client ──► Replica 2 ──► "Alice"   ❌ stale read, the write is "lost" to this reader
```

Now wait for 2 of 3 on both sides:

```
Write (W=2): Replica 1 ✅, Replica 2 ✅      → write succeeds
Read  (R=2): Replica 2 (Bob), Replica 3 (Alice)
             → at least one of them MUST be Bob, pick the newest version ✅
```

Two sets of 2 out of 3 can't avoid each other. That overlap is the whole idea.

---

## The analogy that makes it click

**A committee of 5 that keeps minutes.**

A decision only counts if **at least 3 members** sign the minutes. Later, to find out what was decided, you ask **any 3 members**.

Since 3 + 3 = 6 > 5, at least one person you ask was in the room for the decision. You might also hear from two people who missed it — so you trust whoever has the **newest-dated** minutes.

Ask only 2 people, and you might pick exactly the 2 who missed the meeting.

---

## The vocabulary

| Term | Meaning |
|---|---|
| **N** | Replication factor — how many nodes store each piece of data |
| **W** | Write quorum — how many replicas must ack a write before it's "successful" |
| **R** | Read quorum — how many replicas must respond to a read |
| **Majority quorum** | ⌊N/2⌋ + 1 nodes (2 of 3, 3 of 5) |
| **Strict quorum** | R and W counted only among the N "home" replicas for that key |
| **Sloppy quorum** | W counted among *any* reachable nodes, even non-home ones |
| **Hinted handoff** | A stand-in node holds a write and forwards it to the real owner later |
| **Read repair** | Fixing stale replicas that a read happened to notice |
| **Anti-entropy** | Background process comparing replicas (often via Merkle trees) and syncing them |

---

## Majority quorums

The simplest rule: **anything important needs a majority** — more than half.

| Cluster size N | Majority | Failures tolerated |
|---|---|---|
| 1 | 1 | 0 |
| 2 | 2 | 0 |
| 3 | 2 | **1** |
| 4 | 3 | 1 |
| 5 | 3 | **2** |
| 6 | 4 | 2 |
| 7 | 4 | **3** |

Why majority is magic: **two majorities always share at least one node.** So:

- Two leaders can't both be elected (each needs a majority of votes; someone would have to vote twice). See [Leader Election](./01-leader-election.md).
- A committed entry is on a majority, so any future majority (e.g. the voters for a new leader) includes someone who has it. This is the core of [Raft and Paxos](./03-raft-and-paxos.md).
- During a network partition, **at most one side** has a majority and can keep working. The other side stops — this is the "C" choice in [CAP](../../basics/05-distributed-systems-theory/01-cap-theorem.md).

```
5 nodes, network splits 3 | 2

   [ A  B  C ]   ║   [ D  E ]
    majority ✅   ║   minority ❌
    keeps going   ║   refuses writes (can't reach 3)
```

---

## Why odd cluster sizes

Look at the table again: **4 nodes tolerate the same 1 failure as 3 nodes.** 6 tolerates the same 2 as 5.

```
3 nodes: majority 2 → can lose 1
4 nodes: majority 3 → can lose 1   ← paid for an extra machine, gained nothing
5 nodes: majority 3 → can lose 2
```

Going even adds cost, adds one more machine that can fail, and makes every write wait for one more ack — with zero extra fault tolerance. An even split (2 | 2) also leaves **no** side with a majority, so the whole cluster stalls.

That's why etcd, ZooKeeper and Consul clusters are almost always **3 or 5** nodes. 7 is rare: more nodes = slower writes, since every write waits for a majority.

---

## R + W > N: tunable quorums

Leaderless (Dynamo-style) databases let you pick R and W per request.

```
N = 3 replicas

  W nodes that acked the write:   [ ●  ●  ○ ]
  R nodes that answered the read: [ ○  ●  ● ]
                                       ▲
                            overlap: at least one node has the new value
```

If **R + W > N**, the read set and write set must overlap. If **R + W ≤ N**, they might not.

| Setting (N=3) | R + W | Overlap? | Good for |
|---|---|---|---|
| W=3, R=1 | 4 | ✅ | Read-heavy; but one dead replica blocks all writes |
| W=1, R=3 | 4 | ✅ | Write-heavy; but one dead replica blocks all reads |
| **W=2, R=2** | 4 | ✅ | Balanced default; tolerates 1 down replica for both |
| W=1, R=1 | 2 | ❌ | Fastest, highest availability, may read stale data |

In **Cassandra** terms: `QUORUM` writes + `QUORUM` reads gives the overlap. `ONE` + `ONE` is fast but eventually consistent.

### How the read picks the "right" answer

The read gets several values back. Each value carries a version (a timestamp in Cassandra, a vector clock in the original Dynamo). The coordinator returns the **newest** one. See [Time and Clocks](./06-time-and-clocks.md) for why timestamps are tricky here.

### R + W > N is NOT full linearizability

It's a strong guarantee, but edge cases leak through:

- **Concurrent writes** — two writers, both "succeed", replicas end up disagreeing on the winner (last-write-wins can silently drop one).
- **Partially failed writes** — a write reaches 1 of 3 nodes and reports failure, but that 1 node keeps the value. Later reads may or may not see it.
- **Sloppy quorums** (below) break the overlap guarantee entirely.
- A read during an in-flight write can see the new value, and a later read can see the old one.

If you need true linearizability, use consensus ([Raft](./03-raft-and-paxos.md)) instead. See [Consistency Models](../../basics/05-distributed-systems-theory/02-consistency-models.md).

---

## Sloppy quorums and hinted handoff

Strict quorums have an availability problem: if 2 of a key's 3 home replicas are unreachable, a `W=2` write fails — even though dozens of other healthy nodes are right there.

A **sloppy quorum** says: "accept the write on *any* W healthy nodes, and sort it out later."

```
Key k's home replicas: A, B, C    (B and C are down)

Strict quorum W=2:
  A ✅  B ❌  C ❌   → only 1 ack → WRITE FAILS ❌

Sloppy quorum W=2:
  A ✅  D ✅ (stand-in for B, stores a "hint: this belongs to B")
  → 2 acks → WRITE SUCCEEDS ✅

Later, B comes back:
  D ──► "here's the write I held for you" ──► B
  D deletes its copy                            (hinted handoff)
```

- ✅ Writes almost never fail — great for "always writable" carts and sessions.
- ❌ A read quorum from A, B, C might **miss** the write sitting on D. R + W > N no longer guarantees overlap.

This was a key design choice in Amazon's **Dynamo** paper. **Cassandra** has hinted handoff too, but note: in Cassandra a hint does **not** count toward the consistency level (except the special `ANY` level). Riak exposes sloppy quorums directly.

---

## Read repair and anti-entropy

Replicas drift apart (missed writes, dead nodes, lost hints). Two mechanisms pull them back together.

### Read repair (on the read path)

```
Client reads key k with R=2 (or the coordinator asks all 3 in the background):

  A → v7
  B → v7
  C → v5   ← stale!

Coordinator returns v7 to client, then writes v7 back to C.  C is repaired.
```

Cheap, but it only fixes keys that **someone reads**. Rarely-read keys can stay stale forever.

### Anti-entropy (in the background)

Replicas periodically compare their data and copy over differences. Comparing every key would be expensive, so systems build **Merkle trees** — hashes of ranges of keys, hashed again up to a single root.

```
             root hash
            /         \
       hash(0-49)   hash(50-99)
        /     \        /     \
     ...      ...   ...      ...

Compare roots. Equal → done. Different → descend only into the subtree that differs.
```

Cassandra's `nodetool repair` and Dynamo/Riak's active anti-entropy use Merkle trees this way.

| | Read repair | Anti-entropy |
|---|---|---|
| Triggered by | A read | Background schedule |
| Fixes | Only keys that get read | Everything, eventually |
| Cost | Small, per read | Heavy I/O during repair |

---

## Where it's used

| System | How it uses quorums |
|---|---|
| **etcd, ZooKeeper, Consul** | Majority quorum of servers for every write and leader election |
| **Raft / Paxos in general** | Commit = replicated on a majority |
| **Cassandra / ScyllaDB** | Tunable consistency levels per query: `ONE`, `QUORUM`, `LOCAL_QUORUM`, `ALL` |
| **Amazon Dynamo (paper), Riak** | Configurable N, R, W; sloppy quorums + hinted handoff |
| **Kafka** | `acks=all` + `min.insync.replicas` — a write needs acks from enough in-sync replicas |
| **MongoDB** | `writeConcern: "majority"` and `readConcern: "majority"` |

---

## Gotchas

- **Quorum size is about *replicas of a key*, not cluster size.** A 100-node Cassandra cluster with N=3 still has quorum = 2.
- **Multi-datacenter quorums are slow.** A global `QUORUM` may wait for a cross-ocean ack. Cassandra's `LOCAL_QUORUM` counts only replicas in the local DC — fast, but weaker across regions. See [Geo-Replication](../07-multi-region-and-scale/01-geo-replication.md).
- **Tail latency.** Waiting for the 2nd-fastest of 3 is fine; waiting for all 3 means you're as slow as the slowest node.
- **Last-write-wins loses data** under concurrent writes. If both writes matter, use vector clocks / CRDTs or a single leader.
- **Even-sized clusters** waste a machine. Use 3 or 5.

---

## Trade-offs

| Choice | Consistency | Availability | Latency |
|---|---|---|---|
| W=N, R=1 | Strong-ish | Writes fail if any replica is down | Slow writes, fast reads |
| W=1, R=N | Strong-ish | Reads fail if any replica is down | Fast writes, slow reads |
| Majority W and R | Overlap guaranteed | Survives minority failures | Moderate |
| W=1, R=1 | Eventual | Highest | Fastest |
| Sloppy quorum | Eventual (no overlap guarantee) | "Always writable" | Fast |
