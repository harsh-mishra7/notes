# CQRS (Command Query Responsibility Segregation)

## Brief

**CQRS splits a system into two sides: a write model that handles commands and enforces rules, and one or more read models shaped purely for answering queries.**

In a normal app, the same tables and the same code serve both "place this order" and "show me the dashboard". That one model ends up a compromise: normalized for safe writes, but needing slow joins for reads; or denormalized for fast reads, but messy to update correctly.

CQRS stops compromising. Writes go to a model built for correctness. Changes flow out (usually as events) to read models built for speed — each one shaped like the screen or API that uses it. The price is that read models are updated **asynchronously**, so they can be slightly behind.

---

## The problem it solves

An e-commerce order system. The write side needs to enforce rules: stock must exist, payment must be valid, an order can't ship before it's paid. A normalized relational schema does this well.

```
orders ── order_items ── products
   │                        │
customers               inventory
```

Now look at what the reads need:

| Screen | Needs |
|---|---|
| Customer "My orders" page | Orders + items + product names + images + shipping status, for one user |
| Warehouse dashboard | Count of unshipped orders per warehouse, live |
| Search | Full-text search over products and order notes |
| Finance report | Revenue per day per category |

Each of these is a different shape. Serving them all from the normalized write tables means 5-way joins, `GROUP BY`s over millions of rows, and full-text search the database is bad at. Reads typically outnumber writes 10:1 to 100:1, so they also hammer the same database the writes depend on.

---

## The analogy that makes it click

**A restaurant kitchen versus the menu board.**

The kitchen (write side) is where orders are validated and cooked. It's organized for doing the work correctly: stations, recipes, stock levels.

The menu board, the "orders ready" screen, and the end-of-day sales sheet (read sides) are each organized for whoever looks at them. Nobody walks into the kitchen to work out what's available — they look at the board. The board is updated **after** the kitchen changes something, so for a moment it might still show a dish that just ran out.

---

## The vocabulary

| Term | Meaning |
|---|---|
| **Command** | A request to change state: `PlaceOrder`, `CancelOrder`. Can be rejected. Returns little or nothing. |
| **Query** | A request for data. Never changes state. |
| **Write model** | The model that handles commands and enforces business rules (invariants). |
| **Read model** | A denormalized view built for a specific query. Also called a view or materialized view. |
| **Projection** | The code that listens to changes and updates a read model. |
| **Projection lag** | How far behind the read model is from the write model. |
| **CQS** | Command-Query Separation: Bertrand Meyer's rule that a *method* should either change state or return data, not both. CQRS applies the idea at the *architecture* level. |

---

## The shape of a CQRS system

```
                 COMMANDS                                    QUERIES
                    │                                           ▲
                    ▼                                           │
          ┌───────────────────┐                     ┌───────────┴──────────┐
          │   Write model     │                     │  Read API            │
          │ (validates rules) │                     └──┬────────┬───────┬──┘
          └─────────┬─────────┘                        │        │       │
                    │ save                             ▼        ▼       ▼
                    ▼                           ┌────────┐ ┌───────┐ ┌──────────┐
          ┌───────────────────┐                 │ Redis  │ │Elastic│ │ Columnar │
          │ Write DB          │                 │ "my    │ │search │ │ DB for   │
          │ (Postgres / event │                 │ orders"│ │       │ │ reports  │
          │  store)           │                 └────▲───┘ └───▲───┘ └────▲─────┘
          └─────────┬─────────┘                      │         │          │
                    │ events / change stream         │         │          │
                    └───────► [ Kafka / bus ] ──► Projections ─┴──────────┘
                                                (one per read model)
```

- The write side **never** serves screens.
- Each read model is **disposable**: drop it and rebuild it from the event history or a fresh export.
- Read and write sides can use **different databases** and **scale independently**.

---

## Projections, step by step

A projection is just a consumer that turns events into rows in a read model.

```
Event: OrderPlaced {order_id: 9, user_id: 42, items: [...], total: 1200}

Projection "my_orders_view":
  1. Look up product names/images (or carry them in the event)
  2. UPSERT into my_orders_view
       user_id=42, order_id=9, total=1200, status="PLACED", items_json=...
  3. Record "last processed position = 1,532"

Event: OrderShipped {order_id: 9}

  1. UPDATE my_orders_view SET status="SHIPPED" WHERE order_id=9
  2. Record "last processed position = 1,533"
```

Rules for projections:

- **Idempotent.** Events arrive at-least-once. Applying `OrderShipped` twice must be harmless. Store the last processed position or event ID, ideally in the same transaction as the read-model update. See [Idempotency, Retries, Timeouts](../../basics/05-distributed-systems-theory/04-idempotency-retries-timeouts.md).
- **Ordered per entity.** Events for order 9 must be applied in order. Partition the event stream by `order_id` (see [Kafka Internals](01-kafka-internals.md)).
- **Rebuildable.** To change a read model's shape, create a new one, replay from the beginning, then switch reads over and drop the old one.

---

## Eventual consistency between the two sides

The projection runs **after** the write commits, so there is a window where the read model is stale.

```
time ─────────────────────────────────────────────────────────►

write DB:     [order 9 PLACED] ─────────────────────────────────
event bus:          └──► OrderPlaced
read model:   (no order 9) ......... (no order 9) ── [order 9] ✅
                                ▲
                         user refreshes here → "where is my order?!"
                         ◄─────── projection lag ──────►
```

Usually lag is milliseconds to a second. Under load or during an outage of the projection it can grow to minutes. Monitor it like Kafka consumer lag (see [Backpressure](05-backpressure.md)). For the theory, see [Consistency Models](../../basics/05-distributed-systems-theory/02-consistency-models.md).

---

## The read-your-writes problem (and fixes)

The user's own changes are the most noticeable case of staleness: they click "Save", the page reloads, and their change isn't there.

| Fix | How it works | Trade-off |
|---|---|---|
| **Optimistic UI** | The client shows the change locally right away, without waiting for the read model | Simple; must handle a later failure |
| **Return the result from the command** | Command response includes the new state (or enough to render it) | Only covers the screen right after the action |
| **Wait for version** | Command returns a version/position (e.g. `v=1533`). The query says "give me data at least as new as 1533"; read side waits briefly or falls back | Accurate; needs projections to track positions |
| **Read from the write side for this user, briefly** | For N seconds after a write, that user's queries hit the write DB | Adds load to the write DB; extra routing logic |
| **Synchronous projection** | Update the critical read model in the same transaction as the write | Strong consistency, but loses independent scaling; only works if same DB |

Most real systems mix these: optimistic UI for the common path, "wait for version" for important pages.

---

## CQRS + event sourcing

They are separate ideas but fit together naturally:

- [Event Sourcing](02-event-sourcing.md) makes the write model an event log. That log is awkward to query ("all accounts with balance > 1000" means replaying everything).
- CQRS supplies the answer: projections build queryable read models from those same events.

```
Command ──► Aggregate (replays its stream) ──► append events ──► Event store
                                                                    │
                                                    subscriptions   ▼
                                     ┌──────────────┬───────────────┐
                                     ▼              ▼               ▼
                               balances view   statements view   fraud features
```

| Combination | Common? | Notes |
|---|---|---|
| CQRS **without** event sourcing | ✅ Very | Write to normal tables; feed read models via [CDC](../02-distributed-transactions/04-change-data-capture.md) or an [Outbox](../02-distributed-transactions/03-transactional-outbox.md) |
| Event sourcing **without** CQRS | Rare | Possible for systems that only ever load one aggregate by ID |
| Both | ✅ Common pairing | The "full" pattern, highest complexity |

Even a simple read replica or a search index fed by CDC is a lightweight form of CQRS.

---

## Where it's used

| System | How it uses CQRS |
|---|---|
| **Search over a primary DB** (Postgres → Elasticsearch/OpenSearch) | Write to the DB, project into a search index for queries. See [Search Engines and Inverted Index](../03-storage-internals/05-search-engines-and-inverted-index.md). |
| **Social feeds / timelines** | Writes are posts; read models are precomputed per-user feeds. See [News Feed](../08-case-studies/03-news-feed.md). |
| **Analytics dashboards** | Operational DB for writes, columnar store for aggregates. See [Row vs Columnar Storage](../03-storage-internals/04-row-vs-columnar-storage.md). |
| **Axon Framework, EventStoreDB/KurrentDB-based apps** | Frameworks built around commands, events, and projections |
| **Database read replicas** | The simplest version: same schema, separate copies for reads. See [Replication](../../basics/04-databases/04-replication.md). |

---

## Trade-offs

| ✅ Gains | ❌ Costs |
|---|---|
| Each read model is shaped exactly for its query → fast, simple reads | More moving parts: bus, projections, multiple stores |
| Read and write sides scale independently | Eventual consistency; read-your-writes needs work |
| Write model stays focused on business rules | Duplicate data in many places |
| Add new views without touching the write side | Projection bugs, lag, and rebuilds to operate |
| Use the best database for each job | Harder debugging: "which store is wrong?" |

---

## Gotchas

- **Don't apply CQRS everywhere.** Use it for the parts with complex rules or very different read/write patterns. Plain CRUD screens don't need it.
- **Commands should not return query data by habit.** Return an ID, a version, or a small result — not a full read model.
- **Don't validate commands against the read model.** It may be stale. Validate against the write model.
- **Plan projection rebuilds.** Replaying years of events can take hours; build the new model alongside the old and switch over.
- **Watch projection lag.** Alert on it; a stuck projection looks like "data silently stopped updating".
