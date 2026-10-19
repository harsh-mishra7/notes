# Exactly-Once Semantics

## Brief

**"Exactly-once" in practice means every message affects the final result exactly one time, even though it may be delivered or processed more than once along the way.**

Truly delivering a message exactly once over an unreliable network is impossible: the sender can never be sure whether a lost reply means "not received" or "received, but the ack got lost". So it either retries (risking duplicates) or doesn't (risking loss).

What systems like Kafka and Flink actually sell as "exactly-once" is **effectively-once**: **at-least-once delivery + idempotency or deduplication**, often with transactions that commit the output and the "I've read up to here" position together. It's real and useful — but it only holds **inside the boundary** the system controls.

---

## The problem: retries create duplicates

Recap from [Message Queues](../../basics/06-building-blocks/05-message-queues.md):

| Guarantee | Risk |
|---|---|
| At-most-once | Messages can be **lost** |
| At-least-once | Messages can be **duplicated** |
| Exactly-once | What we want |

A payment consumer, at-least-once:

```
Consumer: read "charge order 981 ₹2,000"
          ──► call payment provider ✅ (card charged)
          ──► 💀 crash before committing the offset / sending ack
Broker:   offset not committed ──► redeliver the same message
Consumer: ──► call payment provider ✅ (card charged AGAIN) ❌
```

And a producer, at-least-once:

```
Producer ──► "OrderCreated #981" ──► Broker writes it ✅
Producer ◄── ack lost in the network ❌
Producer: timeout, retry ──► Broker writes it AGAIN ──► 2 copies in the log ❌
```

---

## The analogy that makes it click

**Paying a bill online when the page freezes.**

You click "Pay ₹2,000". The page hangs, then shows an error. Did it go through? You can't know. Click again and you might pay twice; don't click and you might not pay at all.

A good billing system solves this not by making the network perfect, but by stamping your payment with a **reference number**. Click "Pay" ten times — the bank sees the same reference and charges once. That's effectively-once: many deliveries, one effect.

---

## The vocabulary

| Term | Meaning |
|---|---|
| **Delivery** | The message arriving at the receiver. |
| **Processing** | The receiver applying its effect (DB write, charge, output message). |
| **Effectively-once** | Duplicates may be delivered, but the *effect* happens once. |
| **Idempotent operation** | Doing it twice = doing it once (`SET x = 5`, not `x = x + 5`). |
| **Deduplication** | Remembering IDs already seen and dropping repeats. |
| **Idempotent producer** | Kafka producer whose retries can't create duplicates in a partition. |
| **Kafka transaction** | Atomically write to several partitions + commit consumer offsets. |
| **Checkpoint** | A consistent snapshot of a stream job's state and input positions (Flink). |
| **Side effect** | Anything outside the system's control (HTTP call, email, external DB). |

---

## Why true exactly-once delivery is impossible

This is the **Two Generals' Problem**. Two parties talking over a channel that can lose messages can never both be *certain* the other got the last message — every ack itself needs an ack.

```
Sender                         Receiver
  │── msg ──────────────────────►│  (processed)
  │         ✕ ◄──────── ack ─────│  (ack lost)
  │
  │  Sender's view: identical to "msg was lost".
  │  Retry  → duplicate possible.
  │  Don't  → loss possible.
```

There is no protocol that removes this ambiguity. So we stop trying to make *delivery* exactly-once and make *processing* safe to repeat:

```
   effectively-once  =  at-least-once delivery  +  idempotent / deduplicated processing
                         (retry until acked)        (repeats have no extra effect)
```

---

## Building block 1: idempotency and dedup

| Technique | How | Example |
|---|---|---|
| **Idempotency key** | Client sends a unique key; server stores key → result and returns the stored result on repeats | Stripe's `Idempotency-Key` header |
| **Dedup table (inbox)** | Insert message ID in the same DB transaction as the effect; unique-key violation = duplicate | [Outbox + inbox](./03-transactional-outbox.md) |
| **Naturally idempotent writes** | Upserts / overwrites by key instead of increments | `UPSERT balance_snapshot WHERE id=7` |
| **Version / sequence numbers** | Apply only if `seq > last_applied_seq` | Kafka idempotent producer, CDC consumers |

The critical detail: **the dedup record and the effect must be committed atomically.** If you mark "seen" and then crash before the effect, you lose the message; if you apply the effect and crash before marking, you duplicate it. See [Idempotency, retries, timeouts](../../basics/05-distributed-systems-theory/04-idempotency-retries-timeouts.md).

---

## Kafka: idempotent producer

Fixes duplicates caused by **producer retries**.

```
Producer gets a Producer ID (PID). Every batch to a partition carries a sequence number.

Producer ──► P0: (PID=17, seq=5) "OrderCreated #981" ──► Broker stores, last_seq[17,P0]=5
         ◄── ack lost
Producer ──► P0: (PID=17, seq=5) retry               ──► Broker: seq 5 already seen → drop, ack ✅
```

- Enabled with `enable.idempotence=true` (the default since Kafka 3.0, with `acks=all`).
- Guarantees **no duplicates and no reordering per partition, per producer session**.
- Doesn't help if the *application* calls `send()` twice for the same thing, or if the producer restarts with a new PID.

## Kafka: transactions

Fix the **consume → process → produce** loop. The problem there: writing output and committing the input offset are two separate steps.

```
Read from "orders" (offset 100)
  ──► produce to "invoices"            ✅
  ──► 💀 crash before committing offset 101
Restart: re-read offset 100 ──► produce invoice AGAIN ❌
```

With transactions, both go in **one atomic unit**:

```
producer.initTransactions()                       // registers transactional.id, fences zombies
loop:
    records = consumer.poll()
    producer.beginTransaction()
    for r in records:
        producer.send("invoices", transform(r))
    producer.sendOffsetsToTransaction(offsets, consumerGroup)   // offsets are part of the txn
    producer.commitTransaction()                  // all-or-nothing
```

How it works underneath (a [2PC](./01-two-phase-commit.md)-style protocol):

```
Producer ──► Transaction Coordinator (a broker; state in internal topic __transaction_state)
  1. Register partitions touched by the txn
  2. Write messages to partitions (not yet visible to read_committed readers)
  3. Commit: coordinator logs PREPARE_COMMIT ──► writes COMMIT markers into every partition
  4. Logs COMPLETE_COMMIT
Consumers with isolation.level=read_committed skip aborted messages and wait for markers.
```

| Piece | Purpose |
|---|---|
| `transactional.id` | Stable ID across restarts, so the coordinator can finish/abort the old instance's txn |
| **Epoch / zombie fencing** | A restarted producer bumps the epoch; the old "zombie" instance's writes are rejected |
| `isolation.level=read_committed` | Downstream consumers only see committed messages |
| Kafka Streams `processing.guarantee=exactly_once_v2` | Turns all of this on for a Streams app |

More on the internals in [Kafka internals](../04-event-driven-architecture/01-kafka-internals.md).

---

## Flink: checkpoints

Flink gets exactly-once **state** by snapshotting everything consistently and rewinding on failure.

```
Source (Kafka) ──► [ map ] ──► [ window count ] ──► Sink
     │  barrier n flows through the stream with the data
     ▼
 When an operator receives barrier n, it snapshots its state to durable storage (e.g. S3).
 Checkpoint n = { source offsets, every operator's state }  — all consistent with each other.

On failure:
  restore all operators from checkpoint n
  rewind sources to the offsets in checkpoint n
  replay ──► records after the checkpoint are processed AGAIN,
             but state was rolled back, so counts end up correct ✅
```

That's exactly-once **for Flink's internal state**. The sink is still a problem: output emitted after checkpoint n was already sent, and will be emitted again on replay. For end-to-end exactly-once, the sink must be:

- **Transactional (two-phase commit sink):** write output into a transaction (e.g. a Kafka transaction), pre-commit on checkpoint, and **commit only when the checkpoint completes**. Downstream `read_committed` readers never see uncommitted output.
- **Or idempotent:** upserts by key into a DB, so replays overwrite with the same values.

Trade-off: with a transactional sink, output becomes visible only every checkpoint interval → added latency. See [Stream processing](../04-event-driven-architecture/04-stream-processing.md).

---

## End-to-end caveats

```
  ┌─────────────── Kafka/Flink exactly-once boundary ───────────────┐
  │                                                                 │
  Kafka topic ──► Flink / Kafka Streams ──► Kafka topic             │
  │                                                                 │
  └─────────────────────────────────────────────────────────────────┘
        ▲                                         │
  HTTP producer retries?                     Consumer calls a payment API,
  (needs idempotency key)                    sends an email, writes to Postgres?
                                             (needs its own dedup / idempotency)
```

| Situation | Covered by Kafka EOS? |
|---|---|
| Kafka → process → Kafka | ✅ Yes, with transactions |
| Producer retries within one session | ✅ Idempotent producer |
| Consumer writes to an external DB | ❌ Store offsets in the same DB transaction, or dedup |
| Consumer calls an external API / sends email | ❌ Needs an idempotency key the API honours; emails can't be unsent |
| App logic sends the same event twice (bug, user double-click) | ❌ Business-level dedup needed |
| Upstream service retries an HTTP call that produces to Kafka | ❌ Dedup at the edge with request IDs |

---

## Where it's used

| System | How it achieves effectively-once |
|---|---|
| **Apache Kafka** | Idempotent producer (PID + sequence), transactions with commit markers, `read_committed` consumers. |
| **Kafka Streams** | `exactly_once_v2` wraps state-store changelog writes, output, and offsets in one transaction. |
| **Apache Flink** | Checkpoint barriers for consistent state; two-phase-commit sinks (e.g. Kafka) for end-to-end. |
| **Stripe API** | `Idempotency-Key` header: retried requests return the original result instead of charging again. |
| **Amazon SQS FIFO** | Deduplication ID: duplicates sent within a 5-minute window are dropped. |
| **Google Cloud Dataflow** | Deduplicates records internally by ID across retries for exactly-once processing within the pipeline. |

---

## Trade-offs

| | **At-most-once** | **At-least-once + idempotency** | **Transactional EOS (Kafka/Flink)** |
|---|---|---|---|
| Loss | ❌ Possible | ✅ None | ✅ None |
| Duplicates in effect | ✅ None | ✅ None (if dedup is right) | ✅ None (inside boundary) |
| Latency | Lowest | Low | Higher (commit / checkpoint intervals) |
| Throughput cost | None | Dedup lookups | Coordinator round trips, markers |
| Works with external systems | — | ✅ If you design keys | ❌ Only for participating systems |

## Gotchas

- **"Exactly-once delivery" in a vendor's docs means exactly-once *processing* within their system.** Always ask: where does the boundary end?
- **Side effects leak.** Anything with an effect outside the transaction (HTTP, email, logs, metrics) can run twice on replay.
- **Dedup windows are finite.** SQS FIFO dedups for 5 minutes; your inbox table gets pruned. A duplicate arriving later slips through.
- **Non-deterministic processing breaks replay.** Using `now()` or random values means the replay produces different output than the first attempt.
- **Interview tip:** never claim "Kafka gives exactly-once, done." Say "at-least-once delivery, idempotent consumers keyed by message ID, and Kafka transactions for Kafka-to-Kafka steps."
