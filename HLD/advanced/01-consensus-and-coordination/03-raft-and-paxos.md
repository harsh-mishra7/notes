# Raft and Paxos

## Brief

**Consensus is getting a group of machines to agree on a single value (or a sequence of values) such that once agreed, it never changes — even if some machines crash and messages get lost.**

Paxos (1989/1998) was the first widely known practical solution, and it is famously hard to understand. Raft (2014) solves the same problem but was designed to be **understandable**: one strong leader, clear terms, and a replicated log.

Almost every strongly consistent distributed system you'll name in an interview — etcd, Consul, ZooKeeper, Spanner, CockroachDB, Kafka KRaft — runs Raft, Paxos, or a close cousin under the hood.

---

## The problem it solves: one truth across many machines

You want a key-value store that survives machine failures, so you run 3 copies. Two clients write at the same time:

```
Client 1: SET x = 1                Client 2: SET x = 2

  Node A receives: x=1, then x=2   → x = 2
  Node B receives: x=2, then x=1   → x = 1   ❌ replicas disagree forever
  Node C receives: x=1 only (crash) → x = 1
```

What you actually need is for every node to apply **the same commands in the same order**. If every node starts in the same state and applies the same log, they all end up identical. This is called **state machine replication**.

```
             agreed log (via consensus)
        ┌───────────────────────────────┐
        │ 1: SET x=1 │ 2: SET x=2 │ ... │
        └───────────────────────────────┘
          │              │             │
          ▼              ▼             ▼
       Node A         Node B        Node C
       x = 2          x = 2         x = 2    ✅ identical
```

Consensus is the machinery that builds that agreed log, safely, while nodes crash and networks misbehave.

### What "correct" means

| Property | Meaning |
|---|---|
| **Agreement / safety** | No two nodes ever decide different values for the same log slot |
| **Validity** | The decided value was actually proposed by someone |
| **Termination / liveness** | Eventually something gets decided (as long as a majority is up and talking) |

**FLP impossibility** (1985) proves that in a fully asynchronous network, no algorithm can guarantee all three if even one node may crash. Raft and Paxos choose: **safety always, liveness only when the network behaves "well enough"** (timeouts eventually work).

---

## The analogy that makes it click

**A ship's captain and a logbook copied by the crew.**

- One captain (leader) writes entries into the official log. Crew members (followers) copy each entry into their own books.
- An entry is official (**committed**) once **more than half** the crew have copied it. Now, even if some books burn, a majority still has it.
- If the captain goes silent, a crew member calls a vote. Each "reign" gets a number (**term**). A newer term always outranks an older one.
- You can only become captain if your logbook is **at least as up to date** as the majority who vote for you — so a new captain never forgets an official entry.

---

## The vocabulary

| Term | Meaning |
|---|---|
| **Replicated log** | Ordered list of commands every node applies in the same order |
| **Leader / Follower / Candidate** | Raft's three roles |
| **Term** | Logical "election number"; increases with each election |
| **AppendEntries** | RPC the leader uses to replicate entries (and as heartbeat) |
| **RequestVote** | RPC a candidate uses to ask for votes |
| **Commit index** | Highest log index known to be safely stored on a majority |
| **Proposer / Acceptor / Learner** | Paxos roles |
| **Ballot / proposal number** | Paxos's version of a term |

---

## Raft

### Roles and terms

```
             times out,                  receives votes
             starts election             from majority
  ┌──────────┐ ───────────► ┌───────────┐ ───────────► ┌────────┐
  │ Follower │              │ Candidate │              │ Leader │
  └──────────┘ ◄─────────── └───────────┘              └────────┘
        ▲      discovers leader                             │
        │      or higher term                               │
        └─────────────── discovers higher term ─────────────┘
```

Time is split into **terms**: 1, 2, 3... Each term starts with an election and has **at most one leader**. Every message carries the sender's term. If a node sees a higher term, it updates its own and steps down to follower. Stale leaders get demoted the moment they talk to anyone newer.

### Leader election

```
1. Followers expect heartbeats (empty AppendEntries) from the leader.
2. Follower B hears nothing for its election timeout (randomized, e.g. 150–300 ms).
3. B: term = term + 1, becomes Candidate, votes for itself.
4. B sends RequestVote(term, lastLogIndex, lastLogTerm) to everyone.
5. Each node grants at most ONE vote per term, and only if B's log
   is at least as up-to-date as its own.
6. B gets votes from a majority → B is Leader. Sends heartbeats immediately.
```

**Randomized timeouts** are the trick that avoids endless split votes: one node usually times out first and wins before others even start.

### Log replication

```
Client ──► Leader: "SET x=3"

Leader appends entry (index 7, term 4) to its log
Leader ──► AppendEntries(prevIndex=6, prevTerm=4, entries=[7]) ──► all followers

  Follower A: ✅ appended
  Follower B: ✅ appended
  Follower C: (slow, no reply yet)

Leader + A + B = 3 of 5 → majority → entry 7 is COMMITTED
Leader applies SET x=3 to its state machine, replies to client ✅
Next heartbeat tells followers: commitIndex = 7 → they apply it too
```

**The consistency check:** each AppendEntries includes the index and term of the entry *just before* the new ones. If a follower's log doesn't match there, it rejects. The leader then steps back one entry at a time until logs match, and overwrites the follower's conflicting tail. This keeps every follower's log a prefix of the leader's.

```
Leader:     [1:t1][2:t1][3:t2][4:t3][5:t3]
Follower:   [1:t1][2:t1][3:t2][4:t2]          ← entry 4 from a dead leader's term
                                  ▲
                         mismatch → leader overwrites from index 4
Follower:   [1:t1][2:t1][3:t2][4:t3][5:t3]    ✅
```

### Commit index

- An entry is **committed** once the leader has stored it on a majority.
- Committed entries are **never** lost or changed.
- Uncommitted entries *can* be overwritten (see above) — that's fine, the client was never told "success".
- Subtle rule: a leader only counts replicas to commit entries from **its own current term**. Older-term entries get committed indirectly when a newer entry after them commits. (This closes a real bug described in the Raft paper.)

### Why Raft is safe

| Guarantee | How Raft gets it |
|---|---|
| **One leader per term** | Each node votes once per term; a majority is needed; two majorities overlap ([Quorums](./02-quorums.md)) |
| **Leader has all committed entries** | Voters refuse candidates with less up-to-date logs; a committed entry is on a majority, and a winner needs a majority, so at least one voter has it |
| **Logs never diverge on committed entries** | AppendEntries consistency check + leader overwrites only uncommitted tails |
| **Stale leaders can't do damage** | Their term is lower; followers reject them, and they can't get a majority ack |

### Extras real implementations add

- **Snapshots / log compaction** — the log can't grow forever; save state and discard old entries.
- **Membership changes** — adding/removing nodes safely (joint consensus or one-at-a-time).
- **Linearizable reads** — a leader confirms it's still leader (ReadIndex or leader leases) before serving reads, otherwise a deposed leader could return stale data.
- **Pre-vote** — a node checks it *could* win before bumping the term, so a flaky node doesn't keep disrupting a healthy cluster.

---

## Paxos at a high level

**Basic (single-decree) Paxos** agrees on **one** value. Roles: **proposers** suggest values, **acceptors** vote, **learners** find out the result. One machine often plays all three.

```
Phase 1: PREPARE / PROMISE
  Proposer picks a unique ballot n, sends Prepare(n) to acceptors.
  Each acceptor: if n > anything it has promised,
     promise "I'll ignore ballots < n"
     and reply with the highest-ballot value it has ALREADY accepted (if any).

Phase 2: ACCEPT / ACCEPTED
  If a majority promised:
     value = the highest-ballot value reported back, or the proposer's own if none
     send Accept(n, value).
  Each acceptor accepts unless it has since promised a higher ballot.
  Value is CHOSEN once a majority accepts it.
```

The key rule — **"if anyone may already have accepted a value, propose *that* value, not yours"** — is what guarantees that once a value is chosen, every later ballot re-proposes the same value.

**Problem:** competing proposers can keep pre-empting each other with higher ballots (livelock). Fix: elect a distinguished proposer — a leader.

### Multi-Paxos

Running full two-phase Paxos for *every* log slot is slow. **Multi-Paxos** elects a stable leader that runs Phase 1 **once** for all future slots, then does only Phase 2 (one round trip) per entry. That makes it look a lot like Raft.

| | Raft | Multi-Paxos |
|---|---|---|
| Designed for | Understandability | Theoretical minimalism |
| Leader | Required, strong | An optimization (but used in practice) |
| Log | Must be contiguous; no holes | Slots can be decided out of order; holes allowed |
| Leader eligibility | Only nodes with up-to-date logs | Any node; catches up via Phase 1 |
| Spec completeness | Paper covers election, membership, compaction | Many details left to implementers ("Paxos Made Live") |
| Messages per write (steady state) | 1 round trip to a majority | 1 round trip to a majority |

---

## Who uses which

| System | Protocol |
|---|---|
| **etcd** (and so Kubernetes) | Raft |
| **Consul, Nomad, Vault (integrated storage)** | Raft |
| **CockroachDB, TiKV / TiDB, YugabyteDB** | Raft, one group per data range |
| **Kafka KRaft mode** | Raft-based quorum for metadata (replacing ZooKeeper) |
| **MongoDB replica sets** | Raft-inspired election protocol |
| **ZooKeeper** | ZAB (ZooKeeper Atomic Broadcast) — Paxos-like, leader-based |
| **Google Chubby** | Multi-Paxos |
| **Google Spanner** | Multi-Paxos per data split, plus TrueTime ([Time and Clocks](./06-time-and-clocks.md)) |
| **Apache Cassandra** | Paxos only for lightweight transactions (`IF NOT EXISTS`) |

---

## Gotchas

- **Consensus is slow by design.** Every write waits for a majority round trip, and usually an fsync to disk ([Write-Ahead Log](../03-storage-internals/02-write-ahead-log.md)). Across regions, that's 50–150 ms per write.
- **The leader is a throughput ceiling.** Systems like CockroachDB and TiKV scale by running **thousands of Raft groups**, one per data range.
- **A minority partition stops accepting writes.** That's the CAP trade-off: consistency over availability.
- **Reads aren't automatically linearizable.** Reading from a follower, or from a leader that doesn't know it's been deposed, can return stale data.
- **Don't implement it yourself** unless you must. Use etcd's Raft library, HashiCorp Raft, or a ready-made store.
- **Consensus isn't Byzantine-tolerant.** Raft/Paxos assume nodes crash, not lie. Malicious nodes need BFT protocols (PBFT, Tendermint).

---

## Trade-offs

| | Consensus (Raft/Paxos) | Async primary-replica | Leaderless quorums |
|---|---|---|---|
| Consistency | Linearizable | May lose recent writes on failover | Eventual / tunable |
| Write latency | Majority round trip | Local only | W acks |
| Survives | Minority failures, no data loss | Primary loss (with possible loss) | Most failures |
| Partition behavior | Minority side unavailable | Risk of split brain | Both sides writable |
| Use for | Metadata, locks, config, strongly consistent DBs | Typical OLTP replicas | High-availability KV stores |
