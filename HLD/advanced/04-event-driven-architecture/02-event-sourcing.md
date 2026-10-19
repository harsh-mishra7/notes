# Event Sourcing

## Brief

**Event sourcing means storing every change to your data as an immutable event, and treating the current state as something you calculate by replaying those events.**

A normal database stores *what is true now*: `balance = 70`. An event-sourced system stores *what happened*: `Opened`, `Deposited 100`, `Withdrew 30`. The balance of 70 is derived by adding those up.

You gain a perfect audit trail, the ability to rebuild state as of any moment, and the freedom to create brand-new views of old data. You pay with more complexity: replays, snapshots, schema evolution, and eventual consistency on the read side.

---

## The problem it solves: the database forgets

Take a bank account in a regular table:

```
accounts
┌────────────┬─────────┐
│ account_id │ balance │
├────────────┼─────────┤
│ A-42       │   70    │
└────────────┴─────────┘
```

A customer calls: *"Why is my balance 70? Yesterday it was 120."* The table can't answer. Each `UPDATE` overwrote the old value. You might have an audit table bolted on the side, but it's a second source of truth that can drift from the real one.

Other questions the table can't answer:

- What was the balance at 3 pm last Tuesday?
- How many customers added money and then withdrew it within an hour? (A new fraud rule, wanted over **past** data.)
- A bug double-applied a fee last month. Which accounts were affected, and what *should* their balance be?

With event sourcing, the history **is** the data, so all of these become queries over the event log.

---

## The analogy that makes it click

**A bank statement versus the number on an ATM screen.**

The ATM shows one number: your balance. The statement lists every transaction. If the two ever disagree, the **statement wins** — the balance is just the sum of the statement.

Event sourcing makes the statement the source of truth, and the balance becomes a convenient, rebuildable summary. Accountants have worked this way for centuries: you never erase a ledger entry; you add a correcting entry.

Same with chess: you can record the board position, or you can record the moves. From the moves you can recreate the board at any point in the game. From the board alone you can't recover the moves.

---

## The vocabulary

| Term | Meaning |
|---|---|
| **Event** | An immutable fact about the past, named in past tense: `MoneyDeposited`, `OrderShipped`. |
| **Event store** | An append-only database of events, grouped into streams. |
| **Stream** | All events for one entity, e.g. `account-A42`. Ordered by version number. |
| **Aggregate** | The entity whose state is rebuilt from a stream and which validates new commands (account, order). |
| **Command** | A request to change something: `Withdraw 30`. It can be rejected. Events cannot. |
| **Replay / rehydrate** | Rebuilding current state by applying events in order. |
| **Snapshot** | A saved copy of state at some version, so replay can start from there. |
| **Projection** | A read model built by consuming events (see [CQRS](03-cqrs.md)). |
| **Upcasting** | Converting an old event version into the new shape while reading. |

---

## How it works: the bank account

### Writing

```
Command: Withdraw(A-42, 30)
     │
     ▼
1. Load stream "account-A42":
     v1  AccountOpened     {owner: "Riya"}
     v2  MoneyDeposited    {amount: 100}
     v3  MoneyWithdrawn    {amount: 20}
     v4  MoneyDeposited    {amount: 20}

2. Replay → balance = 0 + 100 − 20 + 20 = 100

3. Validate the command: 100 ≥ 30 ✅

4. Append new event:
     v5  MoneyWithdrawn    {amount: 30}      (only if stream is still at v4)

5. Publish v5 to subscribers (projections, other services)
```

Commands are checked against current state; **events are never checked again** — they already happened. Replaying `MoneyWithdrawn` just subtracts; it never says "insufficient funds".

### Rebuilding state is a fold

```
state = initial
for event in stream:
    state = apply(state, event)

apply(state, MoneyDeposited{amt})  → state.balance + amt
apply(state, MoneyWithdrawn{amt})  → state.balance − amt
```

`apply` must be **pure and deterministic**. No calling external APIs, no reading the clock — otherwise replaying tomorrow gives a different answer than today.

### Concurrency: optimistic, by version

Two requests withdraw from the same account at the same moment. Both read up to v4 and both try to write v5.

```
Request X: append v5 expecting version 4  → ✅ succeeds
Request Y: append v5 expecting version 4  → ❌ conflict (stream is now at v5)
           → reload, replay, re-validate, retry
```

This **expected-version check** is the event store's version of a compare-and-set. It stops two writers from both spending the same money.

---

## Snapshots: don't replay a million events

An account with 10 years of daily transactions has thousands of events. Replaying them all on every command is slow.

```
Stream: v1 ... v5000 ... v9998 v9999 v10000
                 ▲
           SNAPSHOT at v5000: {balance: 4,210}

Load = read snapshot (v5000) + replay v5001 .. v10000 only
```

- Take a snapshot every N events (e.g. every 100 or 1,000) or on a timer.
- Snapshots are **a cache, not the source of truth**. You can delete them all and rebuild from events.
- If the aggregate's code changes how state is computed, old snapshots become wrong. Version them and throw away stale ones.
- Many streams are short-lived (an order has ~10 events), so they never need snapshots at all.

---

## Rebuilding and new views

Because every event is kept, you can create a read model that **did not exist** when the events were written:

```
Event log (5 years)  ──replay from v1──►  new projection "monthly_spend_by_category"
```

The same trick fixes bugs. If a projection had a bug, fix the code, wipe the projection, and replay. The events themselves were never wrong, only the interpretation.

You can also do **temporal queries**: replay only up to a timestamp to see state "as of" that time.

---

## Event schema evolution

Events are immutable and kept forever, but your code changes. A `MoneyDeposited` written in 2021 must still be readable in 2026. This is the hardest long-term problem in event sourcing.

| Technique | How it works | Example |
|---|---|---|
| **Additive changes only** | Add optional fields with defaults; never rename or remove | Add `currency` defaulting to `"INR"` |
| **Versioned event types** | `MoneyDeposited_v1`, `MoneyDeposited_v2`; code handles both | v2 splits `amount` into `amount` + `currency` |
| **Upcasting** | When reading, convert old versions into the latest shape before `apply` sees them | v1 → v2 adapter in the loading path |
| **Schema registry** | Avro/Protobuf schemas with compatibility rules checked on publish | Confluent Schema Registry rejects incompatible changes |
| **Copy-and-transform** (last resort) | Write a new stream with migrated events | Big redesigns |

```
Reading old events with an upcaster:

store ──► {type: MoneyDeposited, v:1, amount: 100}
            │ upcast v1 → v2
            ▼
          {type: MoneyDeposited, v:2, amount: 100, currency: "INR"}
            │
            ▼
          apply(state, event)     (only knows v2)
```

Rule of thumb: **design events around business facts, not your current table layout.** `MoneyDeposited` will still make sense in 10 years; `AccountRowUpdated` won't.

---

## Event sourcing vs a normal table (plus a log)

| | **CRUD (state-oriented)** | **Event sourcing** |
|---|---|---|
| Source of truth | Current row | Event log |
| History | Lost (unless you add audit tables) | ✅ Complete, by design |
| "State at time T" | ❌ Hard | ✅ Replay to T |
| New views of old data | ❌ Only if you happened to store it | ✅ Replay into a new projection |
| Simple queries ("all accounts with balance > 1000") | ✅ Just `SELECT` | ❌ Need a projection |
| Complexity | Low | High |
| Correcting mistakes | `UPDATE` the row | Append a compensating event |
| Deleting personal data (GDPR) | `DELETE` | Hard — events are immutable |

Event sourcing is not the same as just publishing events. Many systems update a table **and** emit events (often via the [Transactional Outbox](../02-distributed-transactions/03-transactional-outbox.md) or [Change Data Capture](../02-distributed-transactions/04-change-data-capture.md)). In event sourcing, the events **are** the database; there is nothing else to keep in sync.

---

## Where it's used

| System | How it uses event sourcing |
|---|---|
| **Accounting and banking ledgers** | Double-entry ledgers are event-sourced in spirit: append entries, never edit |
| **Git** | Commits are an append-only history; the working tree is derived from them |
| **Database write-ahead logs** | The log is the truth; tables are a materialized view of it. See [Write-Ahead Log](../03-storage-internals/02-write-ahead-log.md). |
| **EventStoreDB (now KurrentDB), Axon Framework** | Purpose-built event stores / frameworks with streams, expected-version writes, subscriptions |
| **Kafka** | Often used as the event log or the bus that delivers events to projections. See [Kafka Internals](01-kafka-internals.md). |

---

## When NOT to use it

- **Simple CRUD apps.** A blog, a settings page, an admin panel. History adds nothing but cost.
- **No real need for audit or time travel.** If nobody will ever ask "how did we get here?", don't pay for the answer.
- **The team is new to it.** Projections, eventual consistency, versioning, and replays are a steep learning curve.
- **Heavy ad-hoc querying on current state** with no appetite for maintaining projections.
- **Lots of data that must be truly deleted.** Workarounds exist (crypto-shredding: encrypt personal data per user and delete the key), but they add work.

Apply it to the **core domain where history matters** (payments, orders, inventory), not the whole system.

---

## Gotchas

- **Events are forever.** A badly named or badly shaped event haunts you for years.
- **Side effects during replay.** Replaying must not resend emails or recharge cards. Keep side effects out of `apply`; trigger them from projections/handlers that track what they've already done.
- **Long streams** need snapshots; plan for them early.
- **Read models lag behind writes.** Users may not see their own change immediately. See [CQRS](03-cqrs.md).
- **Cross-aggregate invariants** ("username must be unique across all users") don't fit one stream. Use a separate lookup table or a [Saga](../02-distributed-transactions/02-saga-pattern.md).
- **Don't replay to answer every query.** Queries go to projections; replays are for loading one aggregate or rebuilding a projection.
