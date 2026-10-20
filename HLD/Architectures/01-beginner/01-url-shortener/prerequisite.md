# URL Shortener — Prerequisites

Study these before attempting the design. **Must know** first, then **Good to know**.

---

## Must know

| Topic | Why you need it here |
|---|---|
| [Client-server model](../../../basics/02-client-server-and-apis/01-client-server-model.md) | The basic request/response flow of `POST /shorten` and `GET /{code}` |
| [HTTP / HTTPS](../../../basics/01-networking-fundamentals/03-http-https.md) | Redirects (301 vs 302) are the core of the product |
| [API styles](../../../basics/02-client-server-and-apis/02-api-styles.md) | Designing the create and redirect APIs |
| [Latency vs throughput](../../../basics/03-core-scalability-concepts/02-latency-vs-throughput.md) | Redirects must be fast; the system is read-heavy (~100:1) |
| [Vertical vs horizontal scaling](../../../basics/03-core-scalability-concepts/01-vertical-vs-horizontal-scaling.md) | Scaling the stateless app tier |
| [Load balancer](../../../basics/06-building-blocks/01-load-balancer.md) | Spreading traffic across app servers |
| [SQL vs NoSQL](../../../basics/04-databases/01-sql-vs-nosql.md) | Choosing a store for a simple `code → long URL` mapping |
| [Indexing](../../../basics/04-databases/02-indexing.md) | Fast lookup by short code |
| [Caching](../../../basics/06-building-blocks/03-caching.md) | Hot links are served from cache, not the DB |
| [Sharding & partitioning](../../../basics/04-databases/05-sharding-and-partitioning.md) | Billions of URLs don't fit on one machine; also covers ID generation |
| [Consistent hashing](../../../basics/05-distributed-systems-theory/03-consistent-hashing.md) | Distributing codes across shards and cache nodes |
| [Replication](../../../basics/04-databases/04-replication.md) | Read replicas and surviving DB failures |

## Good to know

| Topic | Why you need it here |
|---|---|
| [DNS](../../../basics/01-networking-fundamentals/04-dns.md) | How `sho.rt` resolves to your servers |
| [Availability vs reliability](../../../basics/03-core-scalability-concepts/03-availability-vs-reliability.md) | A dead short link is a broken link everywhere it was shared |
| [CDN](../../../basics/06-building-blocks/04-cdn.md) | Serving redirects from the edge |
| [Rate limiter](../../../basics/06-building-blocks/07-rate-limiter.md) | Stopping spam and abuse on `POST /shorten` |
| [Message queues](../../../basics/06-building-blocks/05-message-queues.md) | Recording click events asynchronously |
| [Bloom filters](../../../advanced/03-storage-internals/03-bloom-filters.md) | Cheap "is this custom alias taken?" checks |
| [Hot keys & hot partitions](../../../advanced/07-multi-region-and-scale/04-hot-keys-and-hot-partitions.md) | One viral link hammering a single shard |
| [Stream processing](../../../advanced/04-event-driven-architecture/04-stream-processing.md) | Real-time click analytics |
| [Row vs columnar storage](../../../advanced/03-storage-internals/04-row-vs-columnar-storage.md) | Storing and querying analytics data |
| [Geo-replication](../../../advanced/07-multi-region-and-scale/01-geo-replication.md) | Low-latency redirects worldwide |

---

**Not in your notes yet:** unique ID generation (base62, counters, Snowflake) — partially covered inside the sharding note.
