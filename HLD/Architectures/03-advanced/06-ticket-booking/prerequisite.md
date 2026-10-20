# Ticket Booking (BookMyShow / Ticketmaster) — Prerequisites

Study these before attempting the design. **Must know** first, then **Good to know**.

---

## Must know

| Topic | Why you need it here |
|---|---|
| [ACID & transactions](../../../basics/04-databases/03-acid-and-transactions.md) | Isolation levels: two people must not get the same seat |
| [Distributed locks](../../../advanced/01-consensus-and-coordination/04-distributed-locks.md) | Temporarily holding a seat during checkout |
| [Idempotency, retries & timeouts](../../../basics/05-distributed-systems-theory/04-idempotency-retries-timeouts.md) | Retried bookings must not double-book or double-charge |
| [Caching](../../../basics/06-building-blocks/03-caching.md) | Seat maps and event pages |
| [Rate limiter](../../../basics/06-building-blocks/07-rate-limiter.md) | Bots at the start of a big sale |
| [Message queues](../../../basics/06-building-blocks/05-message-queues.md) | Queueing users when demand spikes |
| [Hot keys & hot partitions](../../../advanced/07-multi-region-and-scale/04-hot-keys-and-hot-partitions.md) | Everyone wants the same show at the same second |
| [Graceful degradation & load shedding](../../../advanced/06-reliability-and-observability/03-graceful-degradation-and-load-shedding.md) | Load shedding during a sale spike |

## Good to know

| Topic | Why you need it here |
|---|---|
| [Saga pattern](../../../advanced/02-distributed-transactions/02-saga-pattern.md) | Hold seat → pay → confirm, with release on failure |
| [Transactional outbox](../../../advanced/02-distributed-transactions/03-transactional-outbox.md) | Reliably sending confirmations |
| [Consistency models](../../../basics/05-distributed-systems-theory/02-consistency-models.md) | Seat availability shown vs actual |
| [CAP theorem](../../../basics/05-distributed-systems-theory/01-cap-theorem.md) | Choosing consistency over availability for seats |
| [Sharding & partitioning](../../../basics/04-databases/05-sharding-and-partitioning.md) | Partitioning by event / venue |
| [CDN](../../../basics/06-building-blocks/04-cdn.md) | Static event pages |

---

**Not in your notes yet:** concurrency control (optimistic vs pessimistic locking) as its own note, and virtual waiting rooms.
