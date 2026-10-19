# Distributed Locks

## Brief

**A distributed lock makes sure only one process, across many machines, does a particular thing at a time.**

On a single machine, a mutex is easy: the OS knows exactly which thread holds it, and if the process dies, the lock dies with it. Across machines, there is no shared memory, no shared clock, and no reliable way to tell "the lock holder crashed" from "the lock holder is slow."

So every distributed lock is really a **lease with a timeout** — and a lease can expire while its holder still thinks it owns it. The safe designs accept this and add **fencing tokens** so that a stale holder can't do damage.

---

## The problem it solves: two workers, one resource

Two instances of a worker both pick up "generate invoice #123" (maybe the job was retried):

```
NO LOCK:

  Worker 1: read invoice #123 → not generated → generate PDF → email customer
  Worker 2: read invoice #123 → not generated → generate PDF → email customer
                                                                    ❌ customer gets 2 emails

WITH A LOCK:

  Worker 1: acquire lock "invoice:123" ✅ → generate → email → release
  Worker 2: acquire lock "invoice:123" ❌ (held) → skip or wait
```

Locks are used for two very different reasons, and the difference matters:

| Purpose | If the lock fails occasionally... | Example |
|---|---|---|
| **Efficiency** | Some work is done twice. Annoying but OK. | Avoid recomputing the same expensive report |
| **Correctness** | Data gets corrupted, money moves twice. | Only one writer to a file, account, or inventory count |

For **efficiency**, a simple Redis lock is fine. For **correctness**, you need a consensus-backed lock **and** fencing.

---

## The analogy that makes it click

**A hotel room key card that expires at checkout time.**

- The front desk (lock service) gives you a key card valid until 11 AM (**lease**).
- If you want longer, you must come back and extend it (**renewal**).
- If you oversleep past 11, the desk gives the room to someone else. Your card *looks* the same — but the door lock has been reprogrammed to accept only the **newer card number** (**fencing token**). You can't get in and mess up the new guest's things.

Without that reprogrammed door, the expired card would still open the room. That's what an unfenced lock is.

---

## The vocabulary

| Term | Meaning |
|---|---|
| **Lock / mutex** | Permission for exactly one holder to do something |
| **Lease** | A lock that automatically expires after a TTL unless renewed |
| **TTL** | Time-to-live — how long the lease lasts |
| **Fencing token** | A number that increases every time the lock is granted; attached to every write |
| **Owner ID** | A random value identifying who holds the lock, so only the owner can release it |
| **Ephemeral node** | ZooKeeper node that disappears when its client's session dies |
| **Herd effect** | Many waiters all waking up at once when a lock is released |

---

## Why locks across machines are hard

```
Single machine:                          Distributed:

  Thread A ─┐                              Process A ──── network ────┐
            ├──► mutex in RAM                                         ├──► lock service
  Thread B ─┘                              Process B ──── network ────┘
                                              ▲
  ✅ OS knows who holds it                    │ ❌ messages delayed/lost
  ✅ process dies → lock freed                │ ❌ can't tell slow from dead
  ✅ one clock                                │ ❌ each machine has its own clock
                                              │ ❌ process can pause (GC) at ANY moment
```

Because a crashed holder would otherwise hold the lock forever, every distributed lock needs a **timeout**. And as soon as there's a timeout, this can happen:

```
t=0    Client 1 acquires lock (TTL 10 s)
t=1    Client 1 starts a long GC pause / VM gets descheduled
t=10   Lease expires
t=11   Client 2 acquires lock, starts writing to storage
t=15   Client 1 wakes up, still believes it holds the lock, writes to storage
       ❌ both wrote — the lock "worked" but didn't protect anything
```

Nothing the lock service does can prevent this. The fix has to happen at the **resource** being protected.

---

## Fencing tokens

The lock service hands out a **strictly increasing number** with each grant. The storage remembers the highest token it has seen and rejects lower ones.

```
Client 1: acquire ──► lock service ──► token 33
Client 1: (pauses)
          lease expires
Client 2: acquire ──► lock service ──► token 34
Client 2: write(data, token=34) ──► storage ✅  (storage: max_token = 34)
Client 1: (wakes)
Client 1: write(data, token=33) ──► storage ❌  33 < 34, rejected
```

Real-world forms of a fencing check:

```sql
-- Conditional update in a SQL database
UPDATE accounts SET balance = 50, fence = 34
WHERE id = 7 AND fence < 34;
```

- etcd: use the lock key's **revision** as the token; compare-and-swap on revision.
- ZooKeeper: use the znode's **sequence number** or `zxid`.
- Any store with conditional writes (DynamoDB condition expressions, S3 conditional writes with ETags) can enforce it.

The same idea protects leaders from split brain — see [Leader Election](./01-leader-election.md).

---

## Redis locks

### Single-node: `SET NX PX`

The classic pattern (the old `SETNX` + `EXPIRE` pair is not atomic; use one `SET`):

```
SET lock:invoice:123  <random-owner-id>  NX  PX 30000
      │                     │             │    └── auto-expire in 30 s
      │                     │             └── only if Not eXists
      │                     └── unique per client, so we only delete OUR lock
      └── lock name
```

Release must check ownership, atomically, with a Lua script:

```lua
if redis.call("GET", KEYS[1]) == ARGV[1] then
  return redis.call("DEL", KEYS[1])
else
  return 0
end
```

Why the check? Without it: your lease expires, someone else gets the lock, then you finish and `DEL` **their** lock.

Problems with single-node Redis:
- ❌ Redis master dies → lock state is gone (or the replica that's promoted never got the key, since replication is async) → two holders.
- ❌ No fencing token out of the box.
- ✅ Fast and simple. Perfectly fine for **efficiency** locks.

### Redlock

Redlock tries to survive a Redis failure by using **N independent Redis masters** (typically 5):

```
1. Note the start time.
2. Try SET NX PX on all 5 masters, with a short per-node timeout.
3. Lock acquired if:  got it on a majority (≥ 3)
                      AND total time spent < lock TTL.
4. Valid time = TTL − time spent − clock drift margin.
5. If failed, release on all nodes.
```

### The criticism (Kleppmann vs antirez)

Martin Kleppmann's 2016 post "How to do distributed locking" argued Redlock is unsafe for correctness:

| Criticism | Why it matters |
|---|---|
| **No fencing tokens** | Redlock has no monotonic counter, so a paused client can't be fenced off |
| **Relies on timing assumptions** | Assumes bounded network delay, bounded process pauses, and clocks that run at roughly the right rate |
| **Clock jumps break it** | If a Redis node's clock jumps forward (NTP correction), the key expires early → another client can get a majority |
| **Node restarts** | A node that restarts without persisting the key can grant it again (needs fsync or delayed restart) |

Salvatore Sanfilippo (antirez, Redis author) replied defending Redlock under its stated assumptions. The practical takeaway most engineers adopt:

- For **efficiency**: single-node Redis lock is enough; Redlock is overkill.
- For **correctness**: use a **consensus-based** system (etcd, ZooKeeper) **plus fencing tokens**.

---

## ZooKeeper locks

ZooKeeper's lock recipe uses **ephemeral sequential** znodes:

```
/locks/invoice-123
   ├── lock-0000000041   ← client A (lowest → holds the lock)
   ├── lock-0000000042   ← client B, watches 041
   └── lock-0000000043   ← client C, watches 042

1. Create /locks/invoice-123/lock-  (EPHEMERAL | SEQUENTIAL)
2. List children. If mine is the lowest → I hold the lock.
3. Otherwise, watch the node JUST BEFORE mine, wait.
4. Done → delete my node. Or my session dies → ZooKeeper deletes it.
```

- ✅ Watching only the predecessor avoids the **herd effect**.
- ✅ Fair, FIFO ordering.
- ✅ Session death auto-releases.
- ✅ Sequence number doubles as a fencing token.
- ❌ Session expiry is still a timeout: a paused client can lose the lock without knowing. Fencing still needed.

Apache Curator's `InterProcessMutex` implements this recipe.

## etcd locks

etcd has a built-in lock API (`etcdctl lock`, Go `concurrency.Mutex`) built on **leases**:

```
1. Create a lease with TTL (e.g. 10 s), keep it alive in the background.
2. Put a key under /locks/invoice-123/ attached to the lease.
3. The key with the lowest create revision holds the lock;
   others wait for the key before theirs to be deleted.
4. Client dies → stops renewing → lease expires → key deleted → next waiter goes.
```

The key's **revision** is a ready-made fencing token. Since etcd runs [Raft](./03-raft-and-paxos.md), lock state survives the loss of a minority of etcd nodes.

---

## Comparison

| | Redis (single) | Redlock | ZooKeeper | etcd | DB row lock |
|---|---|---|---|---|---|
| Backed by consensus | ❌ | ❌ (independent nodes) | ✅ ZAB | ✅ Raft | Depends on DB |
| Survives server failure | ❌ | Partly | ✅ | ✅ | With HA |
| Fencing token | ❌ (DIY counter) | ❌ | ✅ sequence / zxid | ✅ revision | ✅ version column |
| Auto-release on crash | TTL | TTL | Session timeout | Lease TTL | Transaction/connection end |
| Latency | Very low | Low | Moderate | Moderate | Moderate |
| Good for | Efficiency locks | Debated | Correctness locks | Correctness locks | Locking data you already store there |

Often the simplest correct "lock" is no lock at all: a **database transaction with `SELECT ... FOR UPDATE`**, or an **optimistic version check** on the row itself.

---

## Where it's used

| System | How it uses distributed locks |
|---|---|
| **Kubernetes** | `Lease` objects in etcd for controller leader election |
| **HBase, Hadoop** | ZooKeeper for master election and coordination |
| **Google Chubby** | Coarse-grained lock service (Paxos-based); inspired ZooKeeper; GFS/Bigtable use it for master election |
| **Job schedulers** (e.g. ShedLock, Sidekiq-unique-jobs) | Redis/DB locks so a scheduled job runs once |
| **Patroni (PostgreSQL HA)** | A leader key in etcd/Consul/ZooKeeper decides which node is primary |

---

## Gotchas

- **Every distributed lock is a lease.** Assume it can expire while you hold it.
- **Fencing is enforced by the resource, not the lock.** If your storage can't check a token, you need idempotent or conditional writes instead.
- **Set TTL longer than the work**, or renew in a background thread — and stop working if renewal fails.
- **Always use an owner ID** on release, or you'll delete someone else's lock.
- **Locks hurt throughput and availability.** Can you avoid one with idempotency ([Idempotency, Retries, Timeouts](../../basics/05-distributed-systems-theory/04-idempotency-retries-timeouts.md)), partitioning work by key, or a single-writer design?
- **Don't use clocks to decide lock validity on the client** — see [Time and Clocks](./06-time-and-clocks.md).
