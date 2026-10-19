# Geo-Replication

## Brief

**Geo-replication means keeping copies of your data in data centers in different parts of the world, and keeping those copies in sync.**

Basic [replication](../../basics/04-databases/04-replication.md) puts copies on different machines, usually in the same region. Geo-replication stretches that across continents. The ideas are the same (leaders, followers, sync vs async), but one number changes everything: the network round trip between copies goes from **under 1 ms** to **50–250 ms**.

That gap forces a hard choice. Either writes wait for far-away regions (slow but safe), or they don't (fast, but regions can disagree for a while and you have to handle conflicts).

---

## The problem it solves: one region is too far and too fragile

Your app runs in a single AWS region in Virginia (`us-east-1`). You have users in Mumbai, London and São Paulo.

```
SINGLE REGION

  Mumbai user ─────── ~200 ms round trip ───────► us-east-1 (all data)
  London user ─────── ~80 ms ──────────────────►      │
  São Paulo  ──────── ~120 ms ─────────────────►      │
                                                      ▼
                                       region outage = everyone is down ❌
```

A page that makes 5 sequential calls to the backend costs a Mumbai user about **1 second** of pure network time. And if `us-east-1` has a bad day, every user on Earth is down.

```
GEO-REPLICATED

  Mumbai user ──► ap-south-1  (~10 ms)  ◄───┐
  London user ──► eu-west-2   (~10 ms)  ◄───┼── data replicated between regions
  US user     ──► us-east-1   (~10 ms)  ◄───┘
```

Each user talks to a nearby copy. One region failing doesn't take everyone down.

---

## Why go multi-region

| Reason | What it means | Example |
|---|---|---|
| **Latency** | Serve users from a nearby copy of the data | Indian users read from Mumbai, not Virginia |
| **Disaster tolerance** | Survive the loss of a whole region (power, fiber cut, cloud outage, natural disaster) | See [disaster recovery](03-disaster-recovery-rpo-rto.md) |
| **Data residency / compliance** | Some data must stay in (or may only leave under conditions) a given country or region | GDPR restricts transferring EU personal data outside the EU; India's RBI requires payment data to be stored in India |
| **Scale** | Spread load across regions instead of growing one region forever | Each region handles its own users' traffic |

Note the compliance point flips the usual goal: sometimes you replicate *less*. A user's data may be pinned to their home region instead of copied everywhere.

---

## The analogy that makes it click

**A company with offices in Delhi, London and New York, sharing one set of records.**

- If every change must be phoned through to all three offices and confirmed before it counts, records are always identical — but every change takes as long as the slowest phone call. (**synchronous**)
- If each office writes changes locally and posts a summary to the others overnight, everyone works fast — but for a while the offices disagree, and two offices might change the same record differently. (**asynchronous, multi-leader**)
- If one office (head office) owns each record and the others keep read-only copies, there are no conflicts — but editing a record owned by a far-away office is slow. (**single leader per record**)

Every geo-replication design is one of these trade-offs.

---

## The vocabulary

| Term | Meaning |
|---|---|
| **Region** | A geographic area with one or more data centers (e.g. `us-east-1`, `ap-south-1`). |
| **Availability Zone (AZ)** | An isolated data center (or group) *within* a region, typically ~1–2 ms apart. |
| **RTT** | Round-trip time: request there and response back. |
| **Replication lag** | How far behind a replica is from the source, in time. |
| **Home region** | The region that "owns" a user or record and accepts its writes. |
| **Conflict** | Two regions changed the same data concurrently and the changes disagree. |
| **LWW** | Last Write Wins: keep the version with the highest timestamp. |
| **CRDT** | Conflict-free Replicated Data Type: a data structure whose copies can always be merged automatically. |

---

## Cross-region latency: the numbers to remember

Light in fiber travels about **200,000 km/s**, so every **100 km adds roughly 1 ms of RTT** before any routing overhead. You cannot engineer around physics.

| Path | Typical RTT |
|---|---|
| Same AZ | < 0.5 ms |
| Across AZs in one region | ~1–2 ms |
| US East ↔ US West | ~60–70 ms |
| US East ↔ Western Europe | ~70–90 ms |
| Western Europe ↔ India | ~110–130 ms |
| US East ↔ India | ~180–220 ms |
| US East ↔ Tokyo / Sydney | ~150–200 ms |

(Rough figures; real values depend on provider and route.)

**Interview takeaway:** a synchronous write that must reach another continent costs at least one cross-region RTT, often two. A design that needs 3 round trips between Virginia and Mumbai has ~600 ms of latency baked in.

---

## Sync vs async cross-region replication

Same choice as in [basic replication](../../basics/04-databases/04-replication.md), but the stakes are much higher.

```
SYNCHRONOUS (wait for remote region)

App ─► us-east-1 leader ──── ~80 ms ────► eu-west-1 replica
                        ◄──── "got it" ───
       "OK" to app   (write took ≥ 80 ms)


ASYNCHRONOUS (don't wait)

App ─► us-east-1 leader ──► "OK" to app   (write took ~5 ms)
                        └──── later ────► eu-west-1 replica  (lag: ~100 ms to seconds)
```

| | Synchronous cross-region | Asynchronous cross-region |
|---|---|---|
| Write latency | ❌ +1 RTT or more (tens to hundreds of ms) | ✅ Local speed |
| Data loss if a region dies | ✅ None | ❌ Last few seconds of writes (the lag) |
| Remote region slow/unreachable | ❌ Writes stall (or fail) | ✅ Unaffected |
| Reads in remote region | ✅ Fresh | ❌ Possibly stale |
| CAP view | Leans CP | Leans AP |

Most systems choose **async across regions** and **sync within a region** (across AZs). The systems that do sync across regions (Spanner, CockroachDB) use consensus with a **majority** of regions, so one slow region doesn't stall writes. See [CAP / PACELC](../../basics/05-distributed-systems-theory/01-cap-theorem.md): even with no partition, you trade latency for consistency.

---

## Three topologies

### 1. Single leader (one write region)

```
          writes
            │
            ▼
    ┌──────────────┐  async   ┌──────────────┐
    │  us-east-1   │ ───────► │  eu-west-1   │  read-only
    │   LEADER     │ ───────► │  ap-south-1  │  read-only
    └──────────────┘          └──────────────┘
```

- ✅ No write conflicts. Simple mental model.
- ✅ Reads are local everywhere.
- ❌ Writes from far regions pay the cross-region RTT.
- ❌ Leader region down → writes stop until you fail over.

**Variant: leader per partition (home region).** Each user or record has a home region that leads *its* data. Indian users' rows are led from Mumbai, EU users' rows from Frankfurt. Writes are local for most users, conflicts are still impossible, and it naturally fits data residency. CockroachDB's `REGIONAL BY ROW` tables and Spanner's per-split leaders work this way.

### 2. Multi-leader (every region accepts writes)

```
   ┌────────────┐ ◄────────► ┌────────────┐
   │ us-east-1  │            │ eu-west-1  │
   │  LEADER    │ ◄──┐  ┌──► │  LEADER    │
   └────────────┘    │  │    └────────────┘
                     ▼  ▼
                ┌────────────┐
                │ ap-south-1 │
                │  LEADER    │
                └────────────┘
```

- ✅ Local writes everywhere. A region can fail and others keep writing.
- ❌ **Conflicts**: the same record can be changed in two regions within the lag window.

### 3. Leaderless / quorum across regions

Cassandra-style: replicas in several regions, reads and writes use [quorums](../01-consensus-and-coordination/02-quorums.md). Cassandra offers `LOCAL_QUORUM` (quorum within the local data center only — fast, async to others) vs `EACH_QUORUM` (quorum in every data center — slow, strong). Most deployments use `LOCAL_QUORUM`, which behaves like multi-leader for conflict purposes.

| | Single leader | Leader per partition | Multi-leader | Leaderless |
|---|---|---|---|---|
| Local writes | ❌ Only in leader region | ✅ For "home" users | ✅ | ✅ (with local quorum) |
| Conflicts | ✅ None | ✅ None | ❌ Yes | ❌ Yes |
| Region failure | Failover needed | Failover for that partition | ✅ Keep going | ✅ Keep going |
| Complexity | Low | Medium | High | Medium-high |

---

## Conflict resolution

With multi-leader or leaderless, this happens:

```
t=0   x = "blue" everywhere
t=1   US user sets x = "red"     (in us-east-1)
t=1   EU user sets x = "green"   (in eu-west-1)   ← neither has seen the other yet
t=2   replication crosses the ocean... US has red+green, EU has green+red
      Which one is x?  Both regions must pick the SAME answer.
```

### Last Write Wins (LWW)

Attach a timestamp to each write; the highest timestamp wins everywhere.

- ✅ Simple, deterministic, every replica converges.
- ❌ **Silently throws away** the losing write. The "green" user thinks they saved.
- ❌ Depends on clocks, and clocks drift (see [time and clocks](../01-consensus-and-coordination/06-time-and-clocks.md)). A server with a fast clock wins every conflict.

Fine for "last known location" or "profile photo URL". Terrible for "add item to cart" or a bank balance.

### CRDTs

Data types designed so that merging is always possible and gives the same result in any order.

| CRDT | How it merges | Use |
|---|---|---|
| **G-Counter** | Each region keeps its own count; value = sum of all | View/like counters |
| **PN-Counter** | Two G-Counters: increments and decrements | Counters that go up and down |
| **OR-Set** (observed-remove set) | Tracks adds/removes with unique tags; concurrent add + remove → add wins | Shopping carts, tags, members |
| **LWW-Register** | A single value with LWW semantics | Simple fields |

```
G-Counter for "likes":
  us-east-1: {us: 5, eu: 0}     eu-west-1: {us: 0, eu: 3}
  merge = per-region max → {us: 5, eu: 3} → total 8   (no increments lost ✅)
```

Redis Enterprise Active-Active and Riak use CRDTs. Collaborative editors use related techniques.

### Other options

- **Application-level merge**: keep both versions ("siblings") and let the app or user decide (Amazon's original Dynamo shopping cart merged carts by union).
- **Avoid conflicts**: route every write for a record to its home region. Usually the best answer in an interview.

---

## Real systems

| System | Approach | Consistency |
|---|---|---|
| **Google Spanner** | Data split into ranges, each replicated by a **Paxos** group across zones/regions. **TrueTime** (GPS + atomic clocks with bounded uncertainty) gives globally ordered commit timestamps. | Strong (external consistency); writes pay a majority-of-replicas round trip |
| **CockroachDB** | Spanner-inspired: ranges replicated with **Raft**, hybrid logical clocks instead of special hardware. Multi-region table localities (`REGIONAL BY ROW`, `GLOBAL`). | Serializable; latency depends on where the Raft leaseholder lives |
| **DynamoDB Global Tables** | Multi-active: every replica region accepts writes, replicates asynchronously (typically within about a second). | Eventual across regions; conflicts resolved by **LWW**. AWS has since added an opt-in multi-region strong consistency mode |
| **Aurora Global Database** | One primary (write) region, read-only secondary regions; replication at the storage layer, typically < 1 s lag. Managed cross-region failover/switchover. | Strong in primary; secondaries slightly stale |
| **Cassandra** | Leaderless, multi-datacenter replication; per-query consistency levels (`LOCAL_QUORUM`, `EACH_QUORUM`). | Tunable; LWW per cell |
| **Azure Cosmos DB** | Single-write or multi-write regions; five selectable consistency levels. | Tunable; LWW by default for multi-write conflicts |

For how Paxos/Raft keep replicas agreeing, see [Raft and Paxos](../01-consensus-and-coordination/03-raft-and-paxos.md).

---

## Gotchas

- **Read-your-writes across regions.** A user writes in Mumbai, then a request lands in Singapore and their change isn't there yet. Fix: pin a user to a home region, or route reads after a write to the leader for a few seconds. See [consistency models](../../basics/05-distributed-systems-theory/02-consistency-models.md).
- **Unique constraints break with multi-leader.** Two regions can both accept username `harsh` at the same moment. Uniqueness needs a single authority (one leader for that key, or a consensus-backed store).
- **Auto-increment IDs collide.** Use UUIDs, Snowflake-style IDs with a region bit, or per-region ranges.
- **Async lag = data you lose on failover.** If the leader region dies, the last N seconds of writes may be gone. That's your RPO — see [DR](03-disaster-recovery-rpo-rto.md).
- **Cross-region bandwidth costs money.** Cloud providers charge for inter-region data transfer. Replicating everything everywhere can be a large bill.
- **Chatty cross-region calls kill latency.** One service in region A calling a database in region B on every request undoes the whole point. Keep the request path inside one region.

---

## Trade-offs

| You want | Choose | You give up |
|---|---|---|
| Strong consistency globally | Spanner / CockroachDB (consensus across regions) | Write latency (≥ 1 cross-region RTT) |
| Fast local writes everywhere | Multi-leader / DynamoDB Global Tables | Conflicts, eventual consistency |
| Simplicity, no conflicts | Single leader + read replicas | Slow remote writes, failover on leader-region loss |
| Compliance + local writes | Home-region per user | Cross-region queries get harder |

Related: [active-active vs active-passive](02-active-active-vs-active-passive.md), [sharding](../../basics/04-databases/05-sharding-and-partitioning.md).
