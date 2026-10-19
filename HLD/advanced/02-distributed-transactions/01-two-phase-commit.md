# Two-Phase Commit (2PC)

## Brief

**Two-phase commit is a protocol that makes several separate databases either all commit a transaction or all abort it, so a change spanning them is atomic.**

A single database gives you [ACID transactions](../../basics/04-databases/03-acid-and-transactions.md) for free. But the moment one business action has to write to **two** databases (or two services, or a database plus a message broker), no single engine is in charge. One write can succeed while the other fails, and you're left with half a transaction.

2PC adds a **coordinator** that first asks every participant "can you commit?" (phase 1, *prepare*), and only if everyone says yes tells them all "commit" (phase 2, *commit*). It works, but it's slow and it can **block** when the coordinator dies — which is why most microservice systems avoid it.

---

## The problem: one action, two databases

A bank moves ₹500 from Alice (stored in DB-1) to Bob (stored in DB-2).

```
Step 1: DB-1  UPDATE accounts SET balance = balance - 500 WHERE id = 'alice';  COMMIT ✅
Step 2: DB-2  UPDATE accounts SET balance = balance + 500 WHERE id = 'bob';    💥 crash / timeout

Result: Alice lost ₹500, Bob never got it. Money vanished. ❌
```

Swapping the order doesn't help — then money gets **created** if step 2 fails. Each database only knows about its own local transaction. Nobody is making sure the two go together.

What we want is **atomicity across machines**: both writes happen, or neither does.

---

## The analogy that makes it click

**A wedding ceremony.**

The officiant (coordinator) doesn't just declare two people married. First they ask each person: *"Do you take this person...?"* (prepare). Each person answers *"I do"* — and once they've said it, they've **promised**; they can't walk out anymore (prepared state). Only after **both** say "I do" does the officiant announce *"I now pronounce you married"* (commit). If either says "no", the whole thing is off (abort).

And the weakness: if the officiant faints right after both said "I do" but before the announcement, the couple is stuck at the altar, unsure whether they're married. They can't leave and they can't decide on their own. That's **blocking**.

---

## The vocabulary

| Term | Meaning |
|---|---|
| **Coordinator** (transaction manager) | The node that drives the protocol and makes the final commit/abort decision. |
| **Participant** (resource manager) | A database or service holding part of the transaction. |
| **Prepare / vote** | Phase 1: participant does all the work, makes it durable, locks rows, then votes YES or NO. |
| **Prepared state** | Participant has voted YES. It can no longer abort on its own — it must wait for the coordinator. |
| **Commit / abort decision** | Phase 2: the coordinator's final verdict, sent to everyone. |
| **In-doubt transaction** | A prepared participant that hasn't heard the decision yet. |
| **XA** | The standard interface (from X/Open) that lets one coordinator run 2PC over different databases and brokers. |

---

## How it works

### Phase 1: Prepare (voting)

```
                    Coordinator
                   /           \
       PREPARE tx42             PREPARE tx42
                 /               \
               DB-1              DB-2
  - run the UPDATE              - run the UPDATE
  - write it to WAL (durable)   - write it to WAL (durable)
  - hold row locks              - hold row locks
              \                 /
           VOTE YES          VOTE YES
                 \           /
                  Coordinator
```

A YES vote is a **promise**: "I have done everything needed so that I can commit even if I crash and restart." That's why the participant must write to its [write-ahead log](../03-storage-internals/02-write-ahead-log.md) *before* voting.

### Phase 2: Commit (decision)

```
Coordinator: all YES?  ──► write "COMMIT tx42" to its own log  (this is the point of no return)
                      ──► send COMMIT to DB-1 and DB-2
DB-1, DB-2:  make the change visible, release locks, reply ACK
Coordinator: got all ACKs ──► forget tx42
```

If **any** participant votes NO (or doesn't answer in time), the coordinator logs ABORT and tells everyone to roll back.

### The full timeline

```
Coordinator          DB-1                 DB-2
    │── PREPARE ──────►│                    │
    │── PREPARE ───────────────────────────►│
    │◄── YES ──────────│                    │
    │◄── YES ───────────────────────────────│
    │ [log COMMIT]                          │
    │── COMMIT ───────►│                    │
    │── COMMIT ────────────────────────────►│
    │◄── ACK ──────────│                    │
    │◄── ACK ───────────────────────────────│
    done
```

That's at least **2 network round trips** and several **forced disk writes** (fsyncs) per transaction, with locks held the whole time.

---

## Failure cases, one by one

| What fails | When | What happens |
|---|---|---|
| A participant | Before voting | Coordinator times out, decides ABORT. Safe. ✅ |
| A participant | After voting YES | On restart it reads its log, sees "prepared", and **asks the coordinator** what was decided. ✅ |
| Coordinator | Before writing the decision | Participants that haven't voted can abort. Prepared ones must wait. ⚠️ |
| Coordinator | After logging the decision, before sending it | Prepared participants are **stuck** until the coordinator recovers and resends. ❌ **Blocking** |
| Network partition | During phase 2 | Some participants commit, others wait in doubt until they can reach the coordinator. ⚠️ |

### Why the coordinator crash is so bad

```
DB-1: prepared, holding locks on alice's row ... waiting ...
DB-2: prepared, holding locks on bob's row   ... waiting ...
Coordinator: 💀 (down for 20 minutes)

- DB-1 can't commit:  maybe the coordinator decided ABORT.
- DB-1 can't abort:   maybe the coordinator decided COMMIT and DB-2 already committed.
- Any other query touching alice's row also waits on those locks.
```

A prepared participant **gave up its right to decide**. Asking the other participants only helps if one of them already received the decision; if they are all just "prepared", nobody knows. This is the core weakness of 2PC: **it is a blocking protocol**. Safety is kept (no half-commits), but availability is lost.

In practice, DBAs sometimes resolve stuck in-doubt transactions **by hand** (e.g. Postgres `COMMIT PREPARED` / `ROLLBACK PREPARED`, or XA `XA RECOVER` in MySQL).

---

## Three-Phase Commit (3PC), briefly

3PC tries to remove the blocking by adding a middle step:

```
1. CanCommit?   ──► votes
2. PreCommit    ──► "everyone voted yes, get ready" (acks)
3. DoCommit     ──► commit
```

The idea: if a participant has reached **PreCommit**, it knows everyone voted YES, so on coordinator timeout it can safely commit by itself. Participants can elect a new coordinator and finish.

The catch: 3PC assumes **bounded network delays** (a synchronous network). With a real network partition, one side may time out and commit while the other times out and aborts → inconsistent. Because of this, plus an extra round trip, **3PC is rarely used in practice**. The modern answer to "2PC blocks when the coordinator dies" is to make the coordinator itself **replicated with consensus** ([Raft/Paxos](../01-consensus-and-coordination/03-raft-and-paxos.md)) so its decision survives a crash. Google Spanner does exactly this: 2PC across Paxos groups.

---

## XA: 2PC as a standard

**XA** is the X/Open standard API between a transaction manager and resource managers. If a database or broker "supports XA", an external coordinator can drive its prepare/commit.

```
            Transaction Manager (e.g. Java EE / JTA, Atomikos, Narayana)
              │ xa_prepare / xa_commit / xa_rollback
     ┌────────┼──────────────┐
  PostgreSQL  MySQL (InnoDB)  ActiveMQ / IBM MQ
```

| | XA |
|---|---|
| Supported by | PostgreSQL (`PREPARE TRANSACTION`), MySQL InnoDB, Oracle, SQL Server, IBM MQ, ActiveMQ |
| Not supported by | Most NoSQL stores, Kafka, most cloud-managed queues, HTTP APIs |
| Pain points | Lowest common denominator; in-doubt transactions; the coordinator often lives inside the app server and becomes a SPOF; poor performance |

---

## Why microservices avoid 2PC

| Problem | Why it hurts in microservices |
|---|---|
| **Blocking** | One slow or dead service holds locks in every other service. |
| **Latency** | Extra round trips + fsyncs on every request; the transaction is as slow as the slowest participant. |
| **Lower availability** | All participants and the coordinator must be up. 5 services at 99.9% each → ~99.5% for the transaction. |
| **Lock contention** | Rows stay locked across network calls, killing throughput on hot rows. |
| **Tech support** | Services use different stores (Mongo, Kafka, Redis, a third-party payments API) — most can't take part in XA. |
| **Coupling** | Services must share a transaction manager, breaking "each service owns its data" ([Monolith vs Microservices](../05-microservices-patterns/01-monolith-vs-microservices.md)). |

So instead of strong atomicity, microservices usually accept **eventual consistency** and use:

- [Saga pattern](./02-saga-pattern.md) — chain of local transactions with compensating undo steps.
- [Transactional outbox](./03-transactional-outbox.md) — atomically save state *and* the event to publish.
- [Idempotent consumers](../../basics/05-distributed-systems-theory/04-idempotency-retries-timeouts.md) — make retries safe.

---

## 2PC vs alternatives

| | **2PC** | **Saga** | **Outbox + events** |
|---|---|---|---|
| Atomicity | ✅ Strong, all-or-nothing | ⚠️ Eventual, via compensation | ⚠️ Eventual |
| Isolation | ✅ Locks held until commit | ❌ Intermediate states visible | ❌ Intermediate states visible |
| Blocks on failure | ❌ Yes | ✅ No | ✅ No |
| Latency | High | Low per step | Low |
| Works across any service/API | ❌ Needs XA support | ✅ | ✅ |
| Complexity lives in | The protocol / infra | Your business logic (compensations) | The relay + idempotent consumers |

---

## Where it's used

| System | How it uses 2PC |
|---|---|
| **Google Spanner** | 2PC across shards, with each participant and the coordinator being a Paxos-replicated group, so coordinator failure doesn't block. |
| **CockroachDB, YugabyteDB, TiDB** | Distributed SQL; multi-range transactions use 2PC-style commit over Raft-replicated ranges. |
| **PostgreSQL** | `PREPARE TRANSACTION` / `COMMIT PREPARED` as a building block for external coordinators. |
| **Java EE / JTA, .NET MSDTC** | XA transactions across a database and a message broker in enterprise monoliths. |
| **Kafka transactions** | Uses a 2PC-like protocol internally (transaction coordinator + commit markers) — see [Exactly-once](./05-exactly-once-semantics.md). |

---

## Gotchas

- **2PC gives atomicity, not magic.** It doesn't solve network partitions; it just chooses consistency over availability (see [CAP](../../basics/05-distributed-systems-theory/01-cap-theorem.md)).
- **Prepared transactions hold locks.** In Postgres, an abandoned prepared transaction also blocks VACUUM. Monitor `pg_prepared_xacts`; Postgres ships with `max_prepared_transactions = 0` (disabled) by default.
- **The coordinator's log is critical.** If it's lost, in-doubt participants can never be resolved automatically.
- **"Heuristic" decisions** (an admin or DB unilaterally committing/aborting an in-doubt transaction) can break atomicity — XA reports these as heuristic outcomes.
- **Interview tip:** if you say "use 2PC across microservices", expect the follow-up "what happens when the coordinator dies?" The expected answer is blocking, then "so I'd use a saga + outbox instead."
