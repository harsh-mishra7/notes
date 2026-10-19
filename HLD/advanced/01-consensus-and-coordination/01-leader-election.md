# Leader Election

## Brief

**Leader election is how a group of machines agrees that exactly one of them is "in charge" right now, and picks a new one when that machine dies.**

Many distributed problems get much simpler if one node makes the decisions: one node accepts writes, one node runs the cron job, one node assigns partitions. The hard part isn't picking a leader — it's making sure that **two nodes never both believe they are the leader at the same time**, even when networks are slow, partitioned, or nodes pause for seconds.

In practice you rarely write election code yourself. You lean on a consensus system like **etcd** or **ZooKeeper**, take a **lease**, and protect everything the leader touches with a **fencing token**.

---

## The problem it solves: coordination without a boss is chaos

Imagine 3 instances of a billing service. Every night at midnight, *someone* must charge all subscriptions — exactly once.

```
NO LEADER:

  billing-1 ──► charge all users
  billing-2 ──► charge all users   ← users charged 3 times ❌
  billing-3 ──► charge all users

WITH A LEADER:

  billing-1 (LEADER)   ──► charge all users ✅
  billing-2 (follower) ──► idle, watching the leader
  billing-3 (follower) ──► idle, watching the leader

  billing-1 dies ──► billing-2 is elected ──► takes over the job
```

The same pattern shows up everywhere:

| Situation | What the leader does |
|---|---|
| Single-leader database replication | Accepts all writes, ships them to followers ([Replication](../../basics/04-databases/04-replication.md)) |
| Kafka partitions | One broker is leader per partition; producers write to it |
| Schedulers / cron | Only the leader fires jobs |
| Kubernetes controllers | Only one `kube-controller-manager` / `kube-scheduler` instance acts at a time |
| Consensus protocols | The Raft leader orders all log entries ([Raft and Paxos](./03-raft-and-paxos.md)) |

---

## The analogy that makes it click

**A group project with one shared marker for the whiteboard.**

Whoever holds the marker is the only one allowed to write. Everyone else watches.

- If the marker-holder walks out (crashes), the group agrees on who picks it up next.
- The marker is *borrowed for 10 minutes at a time* — the holder must keep saying "still here!" or the group takes it back (**lease**).
- Each time the marker changes hands, the group writes a new number on it: 1, 2, 3... If someone who stepped out comes back waving marker #2 while #3 is in use, everyone ignores them (**fencing token / epoch**).

---

## The vocabulary

| Term | Meaning |
|---|---|
| **Leader** | The single node allowed to make decisions / accept writes right now |
| **Follower** | A node that defers to the leader and is ready to take over |
| **Term / epoch / generation** | A number that increases with every new leader. Higher number wins. |
| **Lease** | Leadership granted for a fixed time (e.g. 10 s); must be renewed or it expires |
| **Heartbeat** | Periodic "I'm alive" message from the leader |
| **Split brain** | Two nodes both act as leader at the same time |
| **Fencing token** | The epoch number attached to every request so stale leaders get rejected |
| **Quorum** | A majority of nodes; needed to elect a leader safely ([Quorums](./02-quorums.md)) |

---

## Classic algorithms (know them briefly)

These come from textbooks. They assume reliable failure detection, which real networks don't give you — so they're interview background, not production designs.

### Bully algorithm

Every node has an ID. **The highest live ID wins.**

```
Nodes: 1, 2, 3, 4, 5      (5 was leader, 5 crashes)

1. Node 2 notices 5 is silent → sends ELECTION to all higher IDs (3, 4, 5)
2. Nodes 3 and 4 reply "OK, I'm bigger, back off"
3. Node 3 and 4 each start their own election with higher IDs
4. Node 4 gets no reply from 5 → declares itself: COORDINATOR(4) to everyone
```

- ✅ Simple.
- ❌ Lots of messages (O(n²) worst case).
- ❌ If 5 is just *slow* (not dead), 5 and 4 can both think they're leader.

### Ring algorithm

Nodes sit in a logical ring. An ELECTION message travels around, collecting IDs. When it gets back to the starter, the highest ID in the list is announced as leader.

- ✅ O(n) messages per election.
- ❌ A single broken link stalls the ring; same "slow vs dead" problem.

**The real lesson:** both algorithms break when you can't tell a dead node from a slow one. That's why production systems use **majority-based consensus** instead.

---

## How production systems actually do it: leases on a consensus store

Instead of nodes electing each other, they all race to grab a key in a strongly consistent store (etcd, ZooKeeper, Consul). The store itself runs Raft or ZAB, so it **never gives the key to two nodes at once**.

### With etcd

```
1. Each candidate creates a lease with a TTL (say 10 s).
2. Each tries:   "create /election/billing = me   IF it doesn't exist"   (attached to my lease)
3. Exactly one succeeds → that's the leader.
4. Leader keeps the lease alive (KeepAlive every few seconds).
5. Others WATCH the key.
6. Leader dies → stops renewing → lease expires after 10 s → key deleted
   → watchers wake up → race again → new leader.
```

etcd ships this as a ready-made `concurrency.Election` API. Kubernetes uses a similar idea with `Lease` objects for its controller and scheduler leader election.

### With ZooKeeper

```
/election
   ├── n_0000000007   ← created by node A  (smallest → LEADER)
   ├── n_0000000008   ← node B, watches n_..07
   └── n_0000000009   ← node C, watches n_..08
```

1. Each candidate creates an **ephemeral sequential** znode. Ephemeral = deleted automatically when that client's session dies.
2. The node with the **smallest sequence number** is the leader.
3. Each other node watches only the node **just before it** (avoids a "herd" of everyone waking up at once).
4. Leader's session expires → its znode vanishes → the next node is notified and becomes leader.

| | etcd | ZooKeeper |
|---|---|---|
| Underlying consensus | Raft | ZAB (Zab atomic broadcast) |
| Liveness tied to | Lease TTL | Session timeout |
| Election primitive | Create-if-not-exists + lease, or `Election` API | Ephemeral sequential znodes |
| Used by | Kubernetes, many Go systems | Older Kafka (pre-KRaft), HBase, Hadoop HA |

---

## Split brain: the failure you must design for

The scary scenario is not "no leader." It's **two leaders**.

```
t=0   Node A is leader (lease valid until t=10)
t=1   A hits a 15-second GC pause 
t=10  Lease expires. Store thinks A is dead.
t=11  Node B wins election → B is leader, starts writing
t=16  A wakes up. A's code still thinks: "I'm the leader!"
      A writes to the database too  ❌❌  (two leaders writing)
```

A never got a chance to notice its lease expired — it was frozen. Checking "am I still leader?" right before writing doesn't help either: the pause can happen *between* the check and the write.

Causes of split brain:

| Cause | Why it fools the system |
|---|---|
| Long GC / VM pause | Old leader is frozen, then resumes with stale beliefs |
| Network partition | Old leader is alive but cut off; the other side elects a new one |
| Clock drift | Leader thinks its lease has 3 s left; the store thinks it expired ([Time and Clocks](./06-time-and-clocks.md)) |
| Without a majority rule | Both halves of a partition elect their own leader |

The first defense is the **majority rule**: a leader needs votes/acks from more than half the cluster. Two disjoint halves can't both have a majority, so only one side elects. But that alone doesn't stop the *old* leader from acting on stale beliefs. For that you need fencing.

---

## Fencing tokens / epochs: making stale leaders harmless

Every time a new leader is elected, the epoch goes up. The leader **attaches its epoch to every write**. The resource being written (database, storage) **remembers the highest epoch it has seen and rejects anything lower**.

```
Leader A elected with epoch 33
Leader A pauses...
Leader B elected with epoch 34

B ──► storage: write(x=5, epoch=34)   ✅ accepted, storage now remembers 34
A wakes up
A ──► storage: write(x=1, epoch=33)   ❌ rejected: 33 < 34
```

Why this works: correctness no longer depends on A *knowing* it's stale. The **receiver** enforces it.

Where the epoch comes from:

| System | Fencing number |
|---|---|
| Raft | The **term** number |
| ZooKeeper | The znode's sequence number or `zxid` |
| etcd | The key's **revision** (monotonically increasing) |
| Kafka | Controller epoch, partition **leader epoch** |
| HDFS NameNode HA | Epoch numbers in the JournalNodes |

**Catch:** the downstream resource must check the token. If you write to a system that can't (a plain S3 bucket, a third-party API), fencing is weaker — you then need idempotency or conditional writes instead. More in [Distributed Locks](./04-distributed-locks.md).

---

## Choosing the timeouts

```
Lease TTL short (2 s)                       Lease TTL long (30 s)
  ✅ fast failover                            ✅ fewer false elections
  ❌ GC hiccups / network blips trigger       ❌ up to 30 s with NO leader
     needless elections (flapping)               after a real crash
```

Typical values: etcd election timeouts around 1 s, Kubernetes leader-election leases of ~15 s. Pick based on how long you can tolerate "no leader" vs how noisy your network is. Detecting the leader's death is itself a hard problem — see [Gossip and Failure Detection](./05-gossip-and-failure-detection.md).

---

## Where it's used

| System | How it uses leader election |
|---|---|
| **Kubernetes** | `kube-scheduler`, `kube-controller-manager` and many operators use `Lease` objects; only the holder acts |
| **Kafka** | One controller broker (elected via ZooKeeper, or via Raft in KRaft mode); one leader per partition |
| **etcd / Consul** | Raft elects a leader among the store's own servers |
| **MongoDB replica sets** | Members elect a primary (Raft-like protocol); only the primary takes writes |
| **PostgreSQL HA (Patroni)** | Uses etcd/ZooKeeper/Consul as the lock to decide which Postgres is primary |
| **HDFS** | Active/standby NameNode, coordinated via ZooKeeper (ZKFC) |
| **Redis Sentinel** | Sentinels agree (by majority) on promoting a replica when the master fails |

---

## Gotchas

- **Leadership is a belief, not a fact.** A node can never be 100% sure it's still leader. Design so that being wrong is harmless (fencing).
- **Don't elect with fewer than 3 nodes.** With 2 nodes there's no majority after one fails. Use 3 or 5. See [Quorums](./02-quorums.md).
- **The leader is a bottleneck.** All writes go through one node. Scale by *partitioning* — many leaders, each for a slice of the data (like Kafka per partition).
- **Failover isn't instant.** There's always a window of `detection time + election time` with no leader. Clients must retry.
- **Watch out for flapping.** Two nodes trading leadership every few seconds is worse than a slightly slower failover. Add jitter and sensible timeouts.
- **Don't roll your own.** Use etcd, ZooKeeper, Consul, or your database's built-in HA. Hand-written election code is a classic source of outages.

---

## Trade-offs

| Approach | Pros | Cons |
|---|---|---|
| Bully / ring | Simple, no external dependency | Unsafe under partitions and pauses |
| Lease on etcd / ZooKeeper | Battle-tested, majority-safe, easy API | Extra system to operate; failover delay = TTL |
| Built-in consensus (Raft inside the app) | No external dependency, fast | Complex to implement correctly |
| Leaderless (Dynamo-style) | No election, no failover gap | Must handle conflicts; weaker consistency ([Quorums](./02-quorums.md)) |
