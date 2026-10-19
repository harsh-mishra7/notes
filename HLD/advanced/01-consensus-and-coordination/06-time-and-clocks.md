# Time and Clocks

## Brief

**In a distributed system there is no single "now" — every machine has its own clock, those clocks drift apart, and so you can't reliably order events across machines just by comparing timestamps.**

Wall-clock time is fine for showing users "posted 5 minutes ago." It is dangerous for deciding **which of two writes happened last**, whether a lease has expired, or whether one event caused another.

Distributed systems use **logical clocks** (Lamport, vector, hybrid) to capture *order* and *causality* without trusting the wall clock. Google Spanner goes the other way: it measures exactly **how wrong** its clocks might be (TrueTime) and waits out the uncertainty.

---

## The problem it solves: timestamps that lie

Two servers, a user updates their profile twice in quick succession. Server B's clock is 2 seconds behind.

```
Real order:   write 1 (name="Al")  →  write 2 (name="Alice")

  Server A (clock correct):   write 1 at 12:00:00.500
  Server B (clock 2 s slow):  write 2 at 11:59:58.700   ← actually happened LATER

Last-write-wins by timestamp:
  11:59:58.700 < 12:00:00.500  → keep write 1 → name = "Al"   ❌ newer write silently lost
```

Nothing crashed. No error was logged. The data is just wrong. This is exactly what can happen in systems that resolve conflicts with **last-write-wins** (e.g. Cassandra's per-cell timestamps) when clocks are skewed.

---

## The analogy that makes it click

**Witnesses in different cities with different watches.**

Three witnesses each write down when they saw something. One watch is fast, one is slow, one was reset mid-day. Comparing their written times tells you little about the true order.

What you *can* trust: "I saw the car crash, **then** I called the police" (same person, ordered), and "I heard about it **from** Alice, so her event came first" (cause before effect). Logical clocks record exactly this kind of before/after knowledge, instead of watch readings.

---

## The vocabulary

| Term | Meaning |
|---|---|
| **Wall clock / time-of-day clock** | "Real" date and time (`System.currentTimeMillis()`); can jump forwards or backwards |
| **Monotonic clock** | Only moves forward; good for measuring durations on one machine, meaningless across machines |
| **Clock skew** | Difference between two clocks at the same instant |
| **Clock drift** | Rate at which a clock gains/loses time (quartz: often tens of ppm ≈ seconds per day) |
| **NTP** | Network Time Protocol — syncs clocks over the network |
| **Happens-before (→)** | A → B if A could have influenced B (same process earlier, or via a message) |
| **Concurrent (‖)** | Neither event happened-before the other |
| **Logical clock** | A counter that tracks order, not real time |

---

## Why wall clocks lie

| Cause | What happens |
|---|---|
| **Drift** | Quartz crystals run slightly fast or slow, and vary with temperature. Unsynced, machines drift apart steadily. |
| **NTP accuracy** | NTP corrects drift, but over the internet accuracy is often a few ms to tens of ms; worse with congested or asymmetric network paths. |
| **NTP jumps** | If a clock is far off, NTP may **step** it — time can jump backwards. Code computing `end - start` with wall time can get negative durations. |
| **Leap seconds** | UTC occasionally inserted a 61st second. Systems that mishandled it have crashed or spun CPU (the 2012 leap second caused widespread Linux/Java issues). Many providers now **smear** the second across hours instead. |
| **VM pauses** | A paused VM's clock may be stale when it resumes. |
| **Misconfiguration** | A server with NTP broken can be minutes or hours off — and nothing alerts you. |

**Rules of thumb:**
- Measure **durations** (timeouts, latency) with the **monotonic** clock.
- Never use wall clocks to decide **ordering** across machines, unless you know and bound the error (like Spanner).
- Lease logic must tolerate skew: give the lease holder a safety margin, and fence writes ([Distributed Locks](./04-distributed-locks.md)).

---

## Happens-before

Leslie Lamport's 1978 paper defined the order we can actually know:

```
Process P1:   a ──────► b ───send m───┐
                                       │
Process P2:   c ──────────────────────► d (receive m) ──► e

a → b        (same process, a first)
b → d        (send happens before receive)
a → e        (transitive: a → b → d → e)
a ‖ c        (no path between them: CONCURRENT — no one can say which was first)
```

Logical clocks are ways to assign numbers that respect this relation.

---

## Lamport clocks

Each process keeps one integer counter `L`.

```
Rules:
  1. Before each local event:      L = L + 1
  2. When sending a message:       L = L + 1, attach L to message
  3. When receiving message (Lm):  L = max(L, Lm) + 1
```

```
P1:  [1] a ──► [2] send ───────────┐
                                    ▼
P2:  [1] c ──► [2] x ─────────► [3] receive (max(2,2)+1 = 3) ──► [4] y
```

Guarantee: **if A → B, then L(A) < L(B).**

But **not** the reverse: `L(A) < L(B)` does **not** mean A happened before B — they might be concurrent. Lamport clocks can't detect concurrency.

What they're good for: a **total order** everyone agrees on. Break ties by process ID: order by `(L, processID)`. Every node sorting by this gets the same sequence — useful for things like totally ordered broadcast or deciding lock order.

---

## Vector clocks

To detect concurrency, each process keeps a **vector** with one counter per process.

```
Rules (process i):
  1. Local event / send:   V[i] = V[i] + 1   (attach V to messages)
  2. Receive with Vm:      V[j] = max(V[j], Vm[j]) for every j, then V[i] = V[i] + 1
```

```
            P1                P2                    P3
a (send)   [1,0,0] ──────► b (receive) [1,1,0]
                           e (send)    [1,2,0] ──────► c (receive) [1,2,1]
d (local)  [2,0,0]
```

Comparing two vectors:

| Comparison | Meaning |
|---|---|
| Every entry of V1 ≤ V2, at least one < | V1 **happened before** V2 |
| Every entry of V2 ≤ V1, at least one < | V2 happened before V1 |
| Some entries bigger, some smaller | **Concurrent** — a real conflict |

Example: `a = [1,0,0]` vs `c = [1,2,1]` → every entry ≤, so **a happened before c** (through b and e). But `d = [2,0,0]` vs `c = [1,2,1]` → d bigger in slot 1, smaller in slots 2 and 3 → **concurrent**. Both writes should be kept and merged (or shown to the user), not silently overwritten.

This is how Amazon's original **Dynamo** detected conflicting shopping-cart versions and returned both "siblings" to the application to merge. **Riak** uses vector clocks / dotted version vectors for the same purpose.

| | Lamport clock | Vector clock |
|---|---|---|
| Size | One integer | One integer **per node** |
| A → B implies smaller timestamp | ✅ | ✅ |
| Can detect concurrency | ❌ | ✅ |
| Scales to many nodes | ✅ | ❌ vectors grow; need pruning |

---

## Hybrid logical clocks (HLC)

Logical clocks have no connection to real time, so you can't ask "show me the data as of 3 PM." Wall clocks have real time but break causality. **HLC** (Kulkarni et al., 2014) combines them.

An HLC timestamp is `(physical part, logical counter)`:

```
On a local event or send:
  pt = local wall clock
  if pt > hlc.physical:  hlc = (pt, 0)
  else:                  hlc = (hlc.physical, hlc.logical + 1)

On receive (message carries m):
  hlc.physical = max(hlc.physical, m.physical, pt)
  logical counter: bumped so the new timestamp is greater than both hlc and m
```

Properties:
- ✅ Respects happens-before, like a Lamport clock.
- ✅ Stays close to real wall time (within the clock skew bound).
- ✅ Fits in a 64-bit timestamp → cheap to store on every row.
- ❌ Still only as "real-time accurate" as NTP; doesn't give Spanner-level external consistency on its own.

**CockroachDB** and **YugabyteDB** use HLCs for MVCC timestamps, with a configured maximum clock offset; CockroachDB nodes shut themselves down if they detect their clock is too far off from peers.

---

## TrueTime in Spanner

Google's approach: don't pretend clocks are exact. **Measure the uncertainty and expose it.**

Each datacenter has **GPS receivers and atomic clocks**. The TrueTime API returns an interval, not a point:

```
TT.now() → [earliest, latest]

    earliest        true time is somewhere in here         latest
       ├─────────────────────────●──────────────────────────┤
                        width ε typically a few ms (≤ ~7 ms)
```

### Commit wait

When a transaction commits with timestamp `s`:

```
1. Pick s = TT.now().latest
2. WAIT until TT.now().earliest > s      ("commit wait", ~ε to 2ε)
3. Only then make the commit visible / reply to the client
```

After the wait, **every** clock in the world is guaranteed to be past `s`. So any transaction that starts after this one finishes is guaranteed to get a **larger** timestamp. That gives **external consistency** (linearizability for transactions) using timestamps alone — enabling lock-free consistent snapshot reads anywhere.

Better clocks = smaller ε = shorter waits. That's why Google invested in the hardware. Spanner uses Multi-Paxos for replication ([Raft and Paxos](./03-raft-and-paxos.md)) and TrueTime for ordering.

---

## Comparison

| | Wall clock | Lamport | Vector | HLC | TrueTime |
|---|---|---|---|---|---|
| Captures causality | ❌ | ✅ (one direction) | ✅ (exact) | ✅ (one direction) | ✅ via commit wait |
| Detects concurrency | ❌ | ❌ | ✅ | ❌ | N/A |
| Close to real time | ✅ (if synced) | ❌ | ❌ | ✅ | ✅ (bounded) |
| Size | 8 bytes | 1 int | N ints | ~8 bytes | interval |
| Special hardware | ❌ | ❌ | ❌ | ❌ | ✅ GPS + atomic clocks |
| Used in | Logs, UI | Total ordering | Dynamo, Riak | CockroachDB, YugabyteDB | Spanner |

---

## Where it's used

| System | How it handles time |
|---|---|
| **Google Spanner** | TrueTime + commit wait for externally consistent transactions |
| **CockroachDB** | HLC timestamps + max clock offset; uncertainty intervals cause read restarts |
| **Cassandra** | Client/coordinator wall-clock timestamps per cell, last-write-wins — needs good NTP |
| **Dynamo (paper), Riak** | Vector clocks to detect conflicting versions |
| **Raft / Kafka** | Avoid wall clocks for ordering entirely: terms and offsets are logical counters |
| **AWS** | Amazon Time Sync Service with tight error bounds ("ClockBound" exposes the error interval, TrueTime-style) |

---

## Gotchas

- **Never order cross-machine events by wall clock** unless you bound the error.
- **Use monotonic clocks for timeouts.** A wall clock stepped backwards can make a timeout never fire.
- **Last-write-wins + skew = silent data loss.** The "later" write might have the earlier timestamp.
- **Monitor clock offset** like any other metric; alert when NTP is unhealthy.
- **Leases depend on clocks running at roughly the same *rate*.** Add safety margins and use fencing ([Leader Election](./01-leader-election.md)).
- **Logs from different machines can appear out of order.** Distributed tracing uses explicit parent/child IDs, not timestamps, for causality ([Logs, Metrics, Traces](../06-reliability-and-observability/02-logs-metrics-traces.md)).
