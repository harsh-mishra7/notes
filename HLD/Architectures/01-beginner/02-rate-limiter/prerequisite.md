# Rate Limiter — Prerequisites

Study these before attempting the design. **Must know** first, then **Good to know**.

---

## Must know

| Topic | Why you need it here |
|---|---|
| [Client-server model](../../../basics/02-client-server-and-apis/01-client-server-model.md) | Where requests come from and what "a client" is |
| [HTTP / HTTPS](../../../basics/01-networking-fundamentals/03-http-https.md) | `429 Too Many Requests` and rate-limit headers |
| [Stateless vs stateful](../../../basics/02-client-server-and-apis/03-stateless-vs-stateful.md) | Counters are state; app servers shouldn't hold it |
| [Vertical vs horizontal scaling](../../../basics/03-core-scalability-concepts/01-vertical-vs-horizontal-scaling.md) | Why a per-server counter breaks with many servers |
| [Load balancer](../../../basics/06-building-blocks/01-load-balancer.md) | Requests from one user land on different servers |
| [Reverse proxy & API gateway](../../../basics/06-building-blocks/02-reverse-proxy-and-api-gateway.md) | Where the rate limiter usually lives |
| [Caching](../../../basics/06-building-blocks/03-caching.md) | Redis as the shared counter store |
| [Latency vs throughput](../../../basics/03-core-scalability-concepts/02-latency-vs-throughput.md) | The limiter is on every request, so it must add ~1 ms |

## Good to know

| Topic | Why you need it here |
|---|---|
| [Single point of failure](../../../basics/03-core-scalability-concepts/04-single-point-of-failure.md) | What happens if Redis goes down — fail open or fail closed? |
| [Consistent hashing](../../../basics/05-distributed-systems-theory/03-consistent-hashing.md) | Sharding counters across a Redis cluster |
| [Consistency models](../../../basics/05-distributed-systems-theory/02-consistency-models.md) | Exact vs approximate counts across nodes |
| [Idempotency, retries & timeouts](../../../basics/05-distributed-systems-theory/04-idempotency-retries-timeouts.md) | How well-behaved clients react to a 429 |
| [Time & clocks](../../../advanced/01-consensus-and-coordination/06-time-and-clocks.md) | Window boundaries and clock skew between servers |
| [Hot keys & hot partitions](../../../advanced/07-multi-region-and-scale/04-hot-keys-and-hot-partitions.md) | One abusive client hammering one counter |
| [Graceful degradation & load shedding](../../../advanced/06-reliability-and-observability/03-graceful-degradation-and-load-shedding.md) | System-wide protection beyond per-client limits |
| [Circuit breaker & bulkhead](../../../advanced/05-microservices-patterns/03-circuit-breaker-and-bulkhead.md) | Related protection patterns between services |
| [Geo-replication](../../../advanced/07-multi-region-and-scale/01-geo-replication.md) | Enforcing a global limit across regions |

---

**Note:** [rate-limiter.md](../../../basics/06-building-blocks/07-rate-limiter.md) already contains the algorithms and the Redis design — read it *after* attempting the design yourself.
