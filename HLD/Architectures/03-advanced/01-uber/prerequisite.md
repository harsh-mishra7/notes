# Uber — Prerequisites

Study these before attempting the design. **Must know** first, then **Good to know**.

---

## Must know

| Topic | Why you need it here |
|---|---|
| [Real-time communication](../../../basics/01-networking-fundamentals/05-realtime-communication.md) | Drivers stream locations every few seconds; riders see the car move |
| [Stateless vs stateful](../../../basics/02-client-server-and-apis/03-stateless-vs-stateful.md) | WebSocket servers hold connections, so they're stateful |
| [Load balancer](../../../basics/06-building-blocks/01-load-balancer.md) | Routing long-lived connections |
| [Reverse proxy & API gateway](../../../basics/06-building-blocks/02-reverse-proxy-and-api-gateway.md) | Single entry point for rider and driver apps |
| [Caching](../../../basics/06-building-blocks/03-caching.md) | Live driver locations live in memory (Redis), not the DB |
| [Message queues](../../../basics/06-building-blocks/05-message-queues.md) | Decoupling location updates, matching, and notifications |
| [ACID & transactions](../../../basics/04-databases/03-acid-and-transactions.md) | A trip and its payment must be consistent |
| [Sharding & partitioning](../../../basics/04-databases/05-sharding-and-partitioning.md) | Partitioning by city / region |
| [Consistent hashing](../../../basics/05-distributed-systems-theory/03-consistent-hashing.md) | Spreading drivers and trips across nodes |
| [Idempotency, retries & timeouts](../../../basics/05-distributed-systems-theory/04-idempotency-retries-timeouts.md) | A retried "accept ride" or payment must not happen twice |
| [Distributed locks](../../../advanced/01-consensus-and-coordination/04-distributed-locks.md) | Making sure one driver isn't matched to two riders |
| [Hot keys & hot partitions](../../../advanced/07-multi-region-and-scale/04-hot-keys-and-hot-partitions.md) | Airports and stadiums concentrate load in one area |

## Good to know

| Topic | Why you need it here |
|---|---|
| [CAP theorem](../../../basics/05-distributed-systems-theory/01-cap-theorem.md) | Location data can be stale; trip state can't |
| [Consistency models](../../../basics/05-distributed-systems-theory/02-consistency-models.md) | Which data needs strong vs eventual consistency |
| [Replication](../../../basics/04-databases/04-replication.md) | Keeping trip data durable |
| [Monolith vs microservices](../../../advanced/05-microservices-patterns/01-monolith-vs-microservices.md) | Uber is split into location, matching, trip, payment services |
| [Service discovery](../../../advanced/05-microservices-patterns/02-service-discovery.md) | How those services find each other |
| [Circuit breaker & bulkhead](../../../advanced/05-microservices-patterns/03-circuit-breaker-and-bulkhead.md) | A slow payment service shouldn't stop matching |
| [Saga pattern](../../../advanced/02-distributed-transactions/02-saga-pattern.md) | Book trip → charge → pay driver across services |
| [Transactional outbox](../../../advanced/02-distributed-transactions/03-transactional-outbox.md) | Reliably publishing "trip created" events |
| [Kafka internals](../../../advanced/04-event-driven-architecture/01-kafka-internals.md) | The location event stream |
| [Stream processing](../../../advanced/04-event-driven-architecture/04-stream-processing.md) | Live supply/demand per area for surge pricing |
| [Active-active vs active-passive](../../../advanced/07-multi-region-and-scale/02-active-active-vs-active-passive.md) | Staying up when a region fails |

---

**Not in your notes yet:** geospatial indexing (geohash, quadtree, S2) — the core of "find nearby drivers".
