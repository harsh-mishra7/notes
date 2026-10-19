# Gossip and Failure Detection

## Brief

**Failure detection is how nodes in a cluster decide that another node is dead; gossip is how they spread that news (and other state) to everyone without a central coordinator.**

In a distributed system you can never be *sure* a node is dead. You only know it hasn't answered **yet**. A failure detector turns "silence for a while" into "probably dead" — trading speed of detection against false alarms.

Once one node suspects another, the rest of the cluster needs to find out. Telling everyone directly doesn't scale to thousands of nodes. **Gossip** spreads information the way rumors spread: each node tells a few random others, and in a few rounds everyone knows.

---

## The problem it solves: who's alive in a 1,000-node cluster?

A Cassandra cluster with 1,000 nodes needs every node to know which others are up, so it can route reads and writes.

```
Naive: everyone pings everyone

  1,000 nodes × 999 pings each, every second  ≈ 1,000,000 messages/sec  ❌

Central monitor:

  all nodes ──► monitor ──► "node 417 is dead" ──► all nodes
                  ▲
           single point of failure, bottleneck  ❌

Gossip:

  each node talks to ~1–3 random peers per second
  news reaches everyone in O(log N) rounds  ✅  (~10 rounds for 1,000 nodes)
```

The central monitor is a classic [Single Point of Failure](../../basics/03-core-scalability-concepts/04-single-point-of-failure.md). Gossip has no center to lose.

---

## The analogy that makes it click

**Office rumors.**

Nobody sends an all-staff email. You tell two coworkers at the coffee machine, they each tell two more, and by lunch the whole floor knows. Even if a few people are on vacation, the news still gets around through others.

Failure detection is like noticing a colleague hasn't replied in a while. One unanswered message? Probably busy. Silent for two days, and **other people can't reach them either**? Probably out sick. The longer the silence and the more people agree, the more confident you are.

---

## The vocabulary

| Term | Meaning |
|---|---|
| **Heartbeat** | A periodic "I'm alive" message |
| **Timeout** | How long to wait for a heartbeat before suspecting failure |
| **False positive** | Declaring a live node dead (it was just slow) |
| **Detection time** | How long after a real crash until the cluster notices |
| **Suspicion** | An intermediate "maybe dead" state before declaring dead |
| **Phi (φ)** | A continuous suspicion level, instead of a yes/no |
| **Gossip / epidemic protocol** | Spreading data by repeatedly telling random peers |
| **Membership list** | Each node's view of who is in the cluster and their status |
| **Incarnation number** | A counter a node bumps to refute rumors that it's dead |

---

## Heartbeats and timeouts

The simplest detector: nodes send heartbeats every `T`; if none arrives for `timeout`, mark the node dead.

```
Node A heartbeats every 1 s

  ♥    ♥    ♥    ♥         (silence)             → timeout = 3 s
  │────│────│────│─────────────────────X
  0    1    2    3                     6   "A is dead"
```

Two styles:

| | **Push (heartbeat)** | **Pull (ping / probe)** |
|---|---|---|
| How | Node sends "I'm alive" on its own | Monitor asks "are you alive?" and waits for reply |
| Detects | Process stopped sending | Process can't respond in time (a more end-to-end check) |
| Example | Raft leader heartbeats | Load balancer health checks ([Load Balancer](../../basics/06-building-blocks/01-load-balancer.md)) |

### The timeout dilemma

```
Short timeout (1 s)                     Long timeout (30 s)
  ✅ crashes noticed quickly              ✅ few false alarms
  ❌ GC pause / network blip              ❌ traffic sent to a dead node
     → healthy node declared dead            for up to 30 s
     → needless failover, data movement
```

There's no "correct" fixed timeout: network latency changes with load, time of day, and which datacenter you're in. That's what adaptive detectors fix.

**Why you can't do better than "probably":** in an asynchronous network, a crashed node and a very slow one look identical from outside. Every failure detector is a guess. (This is related to the FLP result — see [Raft and Paxos](./03-raft-and-paxos.md).)

---

## Phi accrual failure detector

Instead of a yes/no answer, the **phi accrual** detector (Hayashibara et al., 2004) outputs a **suspicion level φ** that rises the longer a heartbeat is overdue, **relative to how heartbeats normally arrive**.

```
1. Track recent heartbeat inter-arrival times (a sliding window).
     e.g. 1.0 s, 1.1 s, 0.9 s, 1.0 s, 1.2 s  → mean ≈ 1.04 s, small variance

2. Now it's been t seconds since the last heartbeat.
   Ask: "given the usual distribution, how unlikely is a gap this long?"

3. φ = −log10( P(gap ≥ t) )

   φ = 1  → ~10% chance we're wrong if we call it dead
   φ = 2  → ~1%
   φ = 8  → ~0.000001%
```

```
φ
 │                                 ╱
8│ ─ ─ ─ ─ ─ ─ ─ ─ ─ ─ ─ ─ ─ ─ ─ ╱─ ─ ─  threshold → mark DOWN
 │                             ╱
 │                         ╱
 │                   ╱
 │  ___________╱
 └──────────────────────────────────────► time since last heartbeat
    ↑ normal gap
```

Why it's better:
- ✅ **Adapts automatically.** On a jittery network, gaps vary more, so φ rises slower → fewer false alarms.
- ✅ **One knob with meaning.** The threshold is a confidence level, not "N seconds."
- ✅ Different consumers can act at different φ (e.g. stop routing at φ=5, trigger data movement at φ=12).

**Cassandra** uses a phi accrual detector (`phi_convict_threshold`, default 8). **Akka Cluster** uses one too.

---

## Gossip (epidemic) protocols

Every round (say every second), each node:

```
1. Picks 1–3 random peers.
2. Sends its view of the world (e.g. membership list with heartbeat counters/versions).
3. Merges what it receives: for each entry, keep the newer version.
```

How fast does news spread?

```
Round 0:  ●○○○○○○○○○○○○○○○      1 knows
Round 1:  ●●○○○○○○○○○○○○○○      2
Round 2:  ●●●●○○○○○○○○○○○○      4
Round 3:  ●●●●●●●●○○○○○○○○      8
Round 4:  ●●●●●●●●●●●●●●●●     16  ✅  (roughly doubling: O(log N) rounds)
```

| Style | What's exchanged | Use |
|---|---|---|
| **Push** | I send you my updates | Spreads new rumors fast early on |
| **Pull** | I ask for your updates | Finishes the "last few" nodes fast |
| **Push-pull** | Both directions | Fastest overall; common in practice |

Properties:

| | |
|---|---|
| ✅ **Scalable** | Each node sends a constant number of messages per round |
| ✅ **Robust** | No single point of failure; works despite lost messages and dead nodes |
| ✅ **Simple** | No leader, no coordination |
| ❌ **Eventually consistent** | Different nodes see updates at different times |
| ❌ **Redundant traffic** | The same update is received many times |
| ❌ **Probabilistic** | Fast "with high probability", not guaranteed by a deadline |

### Gossip-based failure detection

Each node keeps a **heartbeat counter** it increments, and gossips the whole table:

```
Node A's membership table:
  node | heartbeat | last updated (local time)
  A    | 1043      | now
  B    | 977       | 1 s ago
  C    | 512       | 25 s ago   ← C's counter hasn't increased for a long time → suspect
```

If C's counter stops increasing everywhere, C is dead. No one needs to talk to C directly — the evidence spreads through gossip.

---

## SWIM

**SWIM** (Scalable Weakly-consistent Infection-style Membership, 2002) separates the two jobs: **detect** failures with probing, **spread** results with gossip.

### Failure detection with indirect probes

```
Every protocol period, node A picks a random member B:

  A ──ping──► B
      reply in time?  ✅ B is alive. Done.

  No reply?  Don't conclude yet. Ask k others to try:

  A ──ping-req(B)──► C ──ping──► B
  A ──ping-req(B)──► D ──ping──► B
                         any ack relayed back? ✅ B alive (A↔B link was the problem)
                         none?  ❌ B is SUSPECT
```

Indirect probes cut false positives caused by a single bad network path.

### Suspicion and incarnation numbers

```
B is SUSPECT ──(gossiped)──► everyone
   │
   ├─ B hears it's suspected → bumps its incarnation number
   │  → gossips "B alive, incarnation 5"  → overrides "suspect, incarnation 4" ✅
   │
   └─ no refutation within a timeout → B is DEAD, removed from membership
```

### Piggybacking

SWIM doesn't send separate gossip messages: membership updates **ride along** on ping/ack messages that are being sent anyway. Load per node stays constant no matter the cluster size.

HashiCorp's **memberlist** library (used by **Consul** and **Nomad** for cluster membership, and by **Serf**) implements SWIM with extensions (Lifeguard) that further reduce false positives.

---

## Membership

Membership = "who is in the cluster right now, and what state are they in?" A typical state machine:

```
           join            missed probes            timeout, no refutation
 (new) ──────────► ALIVE ─────────────────► SUSPECT ────────────────────► DEAD
                     ▲                         │                            │
                     └──── refuted (higher ────┘                  cleaned up after
                           incarnation)                           a grace period
                                              graceful shutdown ──► LEFT
```

Membership feeds into everything else:
- **Consistent hashing rings** decide who owns which keys ([Consistent Hashing](../../basics/05-distributed-systems-theory/03-consistent-hashing.md)).
- **Service discovery** decides where to send requests ([Service Discovery](../05-microservices-patterns/02-service-discovery.md)).
- **Quorum and replica selection** skips dead nodes ([Quorums](./02-quorums.md)).

Gossip membership is **eventually consistent**: two nodes may briefly disagree on who's alive. That's fine for routing. For decisions that must be agreed exactly (who is leader, who holds a lock), use consensus instead ([Leader Election](./01-leader-election.md)).

---

## Where it's used

| System | How it uses gossip / failure detection |
|---|---|
| **Apache Cassandra** | Gossip every second to ~1–3 peers for membership and token ownership; phi accrual detector |
| **Amazon Dynamo (paper), Riak** | Gossip for membership and ring state |
| **Consul, Nomad, Serf** | SWIM-based gossip (memberlist) for membership; Raft separately for the catalog/state |
| **Akka Cluster** | Gossip membership + phi accrual detector |
| **Redis Cluster** | Nodes ping each other on a cluster bus with gossip sections; a master is marked failed when a majority of masters agree (PFAIL → FAIL) |
| **Kubernetes** | Kubelets heartbeat via node `Lease` objects; node controller marks nodes NotReady after a timeout |
| **Bitcoin / Ethereum** | Gossip to spread transactions and blocks across peers |

---

## Gotchas

- **Dead vs slow is undecidable.** Every detector trades detection speed for false-positive rate. Pick based on what a false alarm costs (data rebalancing is expensive!).
- **Asymmetric partitions.** A can reach B but B can't reach A. Indirect probes help; simple heartbeats get confused.
- **Overloaded nodes look dead.** A node too busy to answer pings gets marked down, its load moves to neighbors, they overload too → cascading failure. Add suspicion periods and dampening.
- **Gossip is not consensus.** It converges eventually, but gives no "everyone agreed at time T" guarantee.
- **Seed nodes.** New nodes need *someone* to gossip with first. Systems like Cassandra configure a few seed addresses for bootstrapping.
- **Big state = big gossip.** Gossip small digests (versions), then fetch the full data only for entries that are newer.
