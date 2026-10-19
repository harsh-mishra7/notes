# Transactional Outbox

## Brief

**The transactional outbox pattern saves an outgoing event into an "outbox" table in the same database transaction as the business change, and a separate relay later publishes it to the message broker.**

Services constantly need to do two things together: **update their database** and **publish an event** ("OrderCreated"). Those are two different systems, so doing both directly is a *dual write* — and one can succeed while the other fails.

The outbox fixes this by turning two writes into **one local ACID transaction**. Either both the order row and the event row are saved, or neither is. Getting the event from the table to Kafka is then a separate, retryable job.

---

## The problem: the dual write

```python
def create_order(order):
    db.insert("orders", order)               # write 1: database
    kafka.publish("OrderCreated", order)     # write 2: broker
```

Every way this can go wrong:

| Scenario | DB | Kafka | Result |
|---|---|---|---|
| Crash between the two lines | ✅ saved | ❌ never sent | Order exists, nobody downstream knows (no email, no stock reservation) ❌ |
| Kafka down / timeout | ✅ saved | ❌ | Same — and retrying might double-publish |
| Publish first, then DB insert fails | ❌ rolled back | ✅ sent | Downstream acts on an order that **doesn't exist** ❌ |
| Publish inside an open DB transaction, then commit fails | ❌ | ✅ sent | Same ghost event ❌ |

There's no ordering that's safe. You can't wrap Kafka and Postgres in one transaction either — Kafka doesn't support XA [2PC](./01-two-phase-commit.md), and you wouldn't want 2PC anyway.

---

## The analogy that makes it click

**An office "outgoing mail" tray.**

When you finish a contract, you file the signed copy in the cabinet **and** drop the letter to the client into the outgoing tray — in one motion, at your desk. You never walk to the post office yourself. A mail clerk comes by every few minutes, takes whatever is in the tray, posts it, and marks it sent.

If the post office is closed, letters just sit in the tray until it reopens. If the clerk gets sick, the next clerk picks up where they left off. The one thing that never happens: a signed contract with no letter, or a letter about a contract that was never filed.

---

## The vocabulary

| Term | Meaning |
|---|---|
| **Dual write** | Writing to two systems (DB + broker) without a shared transaction. |
| **Outbox table** | A table in the service's own DB that stores events waiting to be published. |
| **Message relay** | A process that reads the outbox and publishes to the broker. |
| **Polling publisher** | A relay that periodically queries the outbox table. |
| **Log tailing** | A relay that reads the DB's change log ([CDC](./04-change-data-capture.md)) instead of querying. |
| **Inbox / processed-messages table** | A consumer-side table of message IDs already handled, used to drop duplicates. |
| **Idempotent consumer** | A consumer for which handling the same message twice has the same effect as once. |

---

## How it works

```
┌──────────────────────── Order Service ────────────────────────┐
│                                                               │
│  BEGIN;                                                       │
│    INSERT INTO orders (...)          ──┐                      │
│    INSERT INTO outbox (...)          ──┤ one local ACID txn   │
│  COMMIT;                             ──┘                      │
│                                                               │
│     ┌────────────── Postgres ──────────────┐                  │
│     │  orders table     │  outbox table    │                  │
│     └──────────────────────────┬───────────┘                  │
└────────────────────────────────┼──────────────────────────────┘
                                 │  read new rows (poll or CDC)
                                 ▼
                         ┌──────────────┐   publish    ┌───────┐
                         │ Message Relay│ ───────────► │ Kafka │ ──► consumers
                         └──────────────┘              └───────┘
```

### The outbox table

```sql
CREATE TABLE outbox (
  id             UUID PRIMARY KEY,          -- becomes the message ID (for dedup)
  aggregate_type TEXT NOT NULL,             -- 'Order'  → used to pick the topic
  aggregate_id   TEXT NOT NULL,             -- '981'    → used as the Kafka key (ordering)
  event_type     TEXT NOT NULL,             -- 'OrderCreated'
  payload        JSONB NOT NULL,
  created_at     TIMESTAMPTZ DEFAULT now()
);
```

### The write path

```sql
BEGIN;
  INSERT INTO orders (id, user_id, total, status) VALUES (981, 42, 2000, 'PENDING');
  INSERT INTO outbox (id, aggregate_type, aggregate_id, event_type, payload)
    VALUES (gen_random_uuid(), 'Order', '981', 'OrderCreated', '{"total":2000,...}');
COMMIT;
```

Crash before COMMIT → neither row exists. Crash after COMMIT → both exist, and the relay will eventually publish. The dual-write problem is gone.

---

## The relay: two ways to get events out

### Option 1: Polling publisher

```
loop every 500 ms:
    rows = SELECT * FROM outbox WHERE published_at IS NULL
           ORDER BY created_at LIMIT 100
           FOR UPDATE SKIP LOCKED;          -- lets several relays share work
    for row in rows:
        kafka.publish(topic_for(row), key=row.aggregate_id, value=row.payload,
                      headers={"message_id": row.id})
    UPDATE outbox SET published_at = now() WHERE id IN (...);   -- or DELETE
```

### Option 2: Log tailing with CDC

The relay doesn't query the table at all. It reads the database's replication log (Postgres WAL / MySQL binlog) and turns every insert into the outbox into a Kafka message. **Debezium** ships an "outbox event router" for exactly this. Details in [Change Data Capture](./04-change-data-capture.md).

```
Postgres WAL ──► Debezium (Kafka Connect) ──► outbox event router ──► topic "Order"
```

| | **Polling** | **CDC / log tailing** |
|---|---|---|
| Setup | ✅ Simple, just SQL | ❌ Needs Debezium/Kafka Connect, replication slot |
| Latency | Poll interval (100 ms – seconds) | Near real-time (milliseconds) |
| DB load | Repeated queries on the outbox | ✅ Reads the log, no queries |
| Ordering | Tricky with concurrent transactions (`created_at` order ≠ commit order) | ✅ Follows commit order in the log |
| Cleanup | Mark/delete rows yourself | Can delete rows right after insert — the log already captured them |
| Good for | Small/medium volume, getting started | High volume, many services |

---

## Why duplicates still happen

The relay is **at-least-once**:

```
Relay: publish msg 7 to Kafka ✅ ──► 💀 crash before marking row 7 as published
Restart: row 7 still unpublished ──► publish msg 7 AGAIN
```

You cannot fully avoid this — the "publish" and the "mark as sent" are again two different systems. So the outbox guarantees **no lost events**, and the consumer must handle **duplicates**. (See [Exactly-once semantics](./05-exactly-once-semantics.md) for why this is fundamental.)

---

## The inbox / idempotent consumer

The other half of the pattern. The consumer records which message IDs it has already processed, in the **same transaction** as its own business change.

```sql
-- consumer: Inventory Service, handling OrderCreated (message_id = 'a1b2...')
BEGIN;
  INSERT INTO processed_messages (message_id) VALUES ('a1b2...');
     -- PRIMARY KEY violation here?  → already handled → ROLLBACK and ack. Done.
  UPDATE stock SET reserved = reserved + 1 WHERE sku = 'HEADPHONES';
COMMIT;
ack the message to Kafka
```

```
                      at-least-once                      dedup by message_id
Producer DB ──outbox──► relay ──► Kafka ──► consumer ──► inbox check ──► business update
            (no loss)          (maybe dup)                (drop dup)
                       ════════ effectively-once end to end ═════════
```

Other ways to be idempotent, without an inbox table:

| Technique | Example |
|---|---|
| Natural idempotency | `SET status = 'SHIPPED'` (same result twice) instead of `count = count + 1` |
| Unique constraint on a business key | `UNIQUE(order_id)` on the shipments table |
| Version / sequence check | Apply event only if `event.version = row.version + 1` |

More on this in [Idempotency, retries, timeouts](../../basics/05-distributed-systems-theory/04-idempotency-retries-timeouts.md).

---

## Where it's used

| System | How it uses the outbox |
|---|---|
| **Debezium** | Built-in Outbox Event Router SMT turns outbox-table inserts into routed Kafka messages. |
| **Sagas** ([Saga pattern](./02-saga-pattern.md)) | Each step commits its state + the next event atomically, so the saga never stalls on a lost event. |
| **Event-driven microservices** | Standard way to publish domain events reliably from a service with a relational DB. |
| **NServiceBus, MassTransit** (.NET), **Eventuate Tram** (Java) | Framework-level outbox + inbox support. |
| **Event sourcing** ([Event Sourcing](../04-event-driven-architecture/02-event-sourcing.md)) | The event store *is* the outbox — events are the source of truth, published from the same log. |

---

## Gotchas

- **The outbox table grows forever** unless you delete or archive published rows. Delete in batches; with CDC you can delete right after inserting.
- **Ordering:** use the aggregate ID as the Kafka key so all events for order 981 land on one partition, in order. With polling, `created_at` order may not match commit order under concurrency — use CDC if strict ordering matters.
- **Relay is a component to monitor.** Alert on "oldest unpublished event age"; a stuck relay silently stops your whole event flow.
- **Schema the payload.** The outbox payload is a public contract with consumers ([API versioning and contracts](../05-microservices-patterns/05-api-versioning-and-contracts.md)), not your internal table shape.
- **Not a fit when the DB has no transactions** across the two writes (e.g. some NoSQL stores) — though stores with single-document atomicity can embed pending events in the same document.
- **Interview tip:** whenever your design says "save to DB, then publish an event", the interviewer is waiting for you to say "dual write — I'd use an outbox."
