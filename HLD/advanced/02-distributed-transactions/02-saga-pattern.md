# Saga Pattern

## Brief

**A saga is a long business transaction split into a sequence of local transactions, where each step has a compensating action that undoes it if a later step fails.**

In microservices, each service owns its own database, so there is no single transaction covering "create order + charge payment + reserve stock". [Two-phase commit](./01-two-phase-commit.md) could lock all of them together, but it's slow and blocks on failure.

A saga gives up on all-or-nothing *at one instant*. Each service commits its own step immediately. If step 3 fails, the saga runs **compensations** for steps 2 and 1 in reverse order. The end result is still "all or nothing" — just **eventually**, not atomically.

---

## The problem: no transaction spans services

An e-commerce checkout touches three services, each with its own DB:

```
Order Service      → orders DB      (create order)
Payment Service    → payments DB    (charge ₹2,000)
Inventory Service  → inventory DB   (reserve 1 × headphones)
```

Without coordination:

```
1. Order created        ✅  committed in orders DB
2. Payment charged      ✅  committed in payments DB
3. Reserve stock        ❌  out of stock!

Now: customer is charged ₹2,000 for an order that can't ship. ❌
```

We can't roll back steps 1 and 2 — they're already committed in other databases. What we *can* do is run **new** transactions that semantically undo them: refund the payment, cancel the order. That's a saga.

---

## The analogy that makes it click

**Booking a trip yourself: flight, hotel, car.**

You book the flight (paid). You book the hotel (paid). You try to rent a car — none available. You don't "roll back time"; you **cancel the hotel** and **cancel the flight**, maybe paying a cancellation fee. Each booking was real and final; each cancellation is a separate, real action.

That's a saga: forward steps that commit for real, and a plan to undo each one with a compensating step if the trip falls apart.

---

## The vocabulary

| Term | Meaning |
|---|---|
| **Local transaction** | One step, an ordinary ACID transaction inside one service's DB. |
| **Compensating transaction** | A step that semantically undoes a previous one (refund, release stock, cancel order). |
| **Choreography** | Services react to each other's events; no central controller. |
| **Orchestration** | A central orchestrator tells each service what to do next. |
| **Pivot transaction** | The go/no-go step. Once it commits, the saga must run to completion. |
| **Retriable transaction** | A step after the pivot that is guaranteed to eventually succeed if retried. |
| **Semantic lock** | A flag like `status = PENDING` that tells others "this record is mid-saga". |

---

## How a saga runs

```
Happy path:
  T1 ──► T2 ──► T3 ──► done ✅

Failure at T3:
  T1 ──► T2 ──► T3 ❌
                 │
         C2 ◄────┘        (compensate T2)
         │
   C1 ◄──┘                (compensate T1)
   done (rolled back) ✅
```

Rules that make compensations work:

1. **Every step before the pivot needs a compensation.** `C_i` undoes `T_i`.
2. **Compensations must not fail permanently.** They are retried until they succeed, so they must be **idempotent** ([Idempotency](../../basics/05-distributed-systems-theory/04-idempotency-retries-timeouts.md)).
3. **Compensation is semantic, not physical.** You don't delete the payment row; you insert a refund. The history stays.
4. **Some actions can't be undone** (an email was sent, a package shipped). Put them **last**, after the pivot, or compensate with another action ("sorry, ignore that email").

---

## Choreography: services react to events

No one is in charge. Each service listens for events and publishes its own.

```
 Order Svc                Payment Svc               Inventory Svc
    │ OrderCreated ──────────►│                          │
    │                         │ PaymentCompleted ───────►│
    │                         │                          │ StockReserved
    │◄───────────────────────────────────────────────────│
    │ mark order CONFIRMED                               │

Failure:
    │                         │                          │ StockFailed
    │                         │◄─────────────────────────│
    │                         │ refund → PaymentRefunded │
    │◄────────────────────────│                          │
    │ mark order CANCELLED                               │
```

Events go through a broker like Kafka ([Message Queues](../../basics/06-building-blocks/05-message-queues.md)), and each service should publish them via a [transactional outbox](./03-transactional-outbox.md) so "update my DB" and "publish event" can't drift apart.

## Orchestration: a central brain

One orchestrator (often its own service) holds the saga's state machine and sends commands.

```
                    ┌──────────────────────┐
                    │  Order Saga          │
                    │  Orchestrator        │
                    │  state: PAYING       │
                    └──┬───────┬────────┬──┘
           1. Create   │       │ 2.Charge│ 3. Reserve
                       ▼       ▼        ▼
                   Order    Payment   Inventory
                   Svc      Svc       Svc
                       ▲       ▲        │
                       │       │        │ "out of stock"
                       │  4. Refund ◄───┘  orchestrator runs compensations
                  5. Cancel
```

### Choreography vs orchestration

| | **Choreography** | **Orchestration** |
|---|---|---|
| Control | Distributed, event-driven | Central orchestrator |
| Coupling | Services know each other's events | Services only know the orchestrator's commands |
| Seeing the whole flow | ❌ Hard — logic is spread across services | ✅ One place, one state machine |
| Adding a step | Touch several services | Change the orchestrator |
| Single point of failure | ✅ None | ⚠️ Orchestrator (make it durable/replicated) |
| Risk | Cyclic event dependencies, "who listens to what?" | Orchestrator grows into a god-service |
| Good for | 2–4 simple steps | Many steps, branching, timeouts, human approvals |

**Rule of thumb:** start with choreography for tiny flows; switch to orchestration once you can't draw the flow from memory.

---

## Worked example: e-commerce checkout (orchestrated)

| Step | Service | Transaction | Compensation |
|---|---|---|---|
| T1 | Order | Create order with `status = PENDING` | Set `status = CANCELLED` |
| T2 | Inventory | Reserve 1 unit (`reserved += 1`) | Release reservation (`reserved -= 1`) |
| T3 | Payment | Charge ₹2,000 — **pivot** | None needed: if it fails, nothing was charged; if it succeeds, the saga only moves forward |
| T4 | Order | Set `status = CONFIRMED` (retriable) | — |
| T5 | Notification | Send confirmation email (retriable) | — |

Note the ordering trick: **reserve stock before charging**. Releasing a reservation is cheap and invisible; refunding a card costs fees and annoys customers. Put the easiest-to-undo steps first and the irreversible ones last.

### Run 1: payment declined

```
T1 Create order (PENDING)        ✅
T2 Reserve stock                 ✅
T3 Charge card                   ❌ declined
C2 Release stock                 ✅
C1 Cancel order                  ✅   → user sees "Payment failed"
```

### Run 2: orchestrator crashes mid-saga

```
T1 ✅  T2 ✅  T3 sent ... 💀 orchestrator crashes
```

The orchestrator must **persist its state after every step** (in its DB or a workflow engine). On restart it reloads "saga 981: waiting for T3", and retries T3 with the **same idempotency key**, so the card isn't charged twice. This is why sagas and idempotency are inseparable.

---

## Isolation anomalies

A saga has **A, C, D** of ACID but **no I**. Other requests can see and act on a half-finished saga.

| Anomaly | Example |
|---|---|
| **Dirty read** | Another service sees stock reserved by a saga that later gets compensated, and shows "only 1 left!" wrongly. |
| **Lost update** | Saga A sets order to CANCELLED during compensation while saga B, unaware, sets it to SHIPPED. |
| **Fuzzy / non-repeatable read** | A report reads the order before and after a compensation within one calculation and gets inconsistent totals. |

### Countermeasures

| Countermeasure | How it works |
|---|---|
| **Semantic lock** | Mark records `PENDING` / `*_IN_PROGRESS`. Other operations check the flag and wait, fail, or treat them specially. |
| **Commutative updates** | Design steps so order doesn't matter (`balance += x` and `balance -= y` commute). |
| **Pessimistic ordering** | Reorder steps so risky reads happen after the pivot, when nothing will be compensated. |
| **Reread value** | Before updating, re-read the record and abort if it changed (optimistic concurrency, version numbers). |
| **Version file** | Record operations as they arrive so they can be applied in the correct order even if they arrive out of order. |
| **By value** | Choose the mechanism per request by risk: high-value orders use 2PC/locks, small ones use a saga. |

---

## Tools

| Tool | What it gives you |
|---|---|
| **Temporal** (and its ancestor **Cadence**, from Uber) | Write the saga as ordinary code; the engine durably records each step, retries activities, and resumes after crashes. Compensations are just code in a `catch`. |
| **AWS Step Functions** | A managed state machine (JSON/ASL) calling Lambdas or services, with `Retry` and `Catch` blocks for compensation paths. |
| **Netflix Conductor**, **Camunda / Zeebe** | Workflow/orchestration engines (Conductor JSON workflows, Camunda BPMN). |
| **Eventuate Tram Sagas**, **Axon** | Java frameworks for orchestrated sagas over messaging. |
| **Kafka + outbox** | DIY choreography. |

```
Temporal-style pseudo-code:

def checkout(order):
    compensations = []
    try:
        create_order(order);       compensations.append(cancel_order)
        reserve_stock(order);      compensations.append(release_stock)
        charge_payment(order)      # pivot
        confirm_order(order)
    except Exception:
        for undo in reversed(compensations):
            undo(order)            # engine retries until it succeeds
        raise
```

---

## Where it's used

| System | How it uses sagas |
|---|---|
| **Uber** | Built Cadence (now Temporal) to run long-running, failure-tolerant workflows like trip and payment flows. |
| **Travel booking** (flights + hotel + car) | The textbook saga: book each, cancel on failure. |
| **E-commerce checkouts** | Order → stock → payment → shipping with compensations. |
| **Banking money transfers across systems** | Debit, credit, and reversal entries instead of a cross-bank lock. |
| **AWS customers** | Step Functions state machines with `Catch` routes to compensation tasks. |

---

## Trade-offs

| ✅ Pros | ❌ Cons |
|---|---|
| No distributed locks, no blocking | No isolation — must design for anomalies |
| Each service keeps its own DB and tech | Every step needs a compensation, written and tested |
| Scales and stays available when one service is slow | Debugging a flow across many services is hard (use [traces](../06-reliability-and-observability/02-logs-metrics-traces.md)) |
| Works with any API, even third-party ones | Users may briefly see intermediate states ("Pending") |

## Gotchas

- **Compensations can't always restore the past.** A refund isn't the same as never charging (fees, bank statements). Design the UX for it.
- **Don't forget timeouts.** A step that never replies must eventually be treated as failed, and its compensation must handle "did it actually happen?" — so make it idempotent.
- **Publish events reliably.** A choreographed saga that loses one event stalls forever. Use the [outbox](./03-transactional-outbox.md).
- **Interview tip:** name the pivot step and explain why you ordered steps the way you did. It shows you understand compensation cost.
