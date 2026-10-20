# Web Crawler — Prerequisites

Study these before attempting the design. **Must know** first, then **Good to know**.

---

## Must know

| Topic | Why you need it here |
|---|---|
| [DNS](../../../basics/01-networking-fundamentals/04-dns.md) | Resolving millions of hostnames is a real bottleneck |
| [HTTP / HTTPS](../../../basics/01-networking-fundamentals/03-http-https.md) | Fetching pages, redirects, status codes |
| [Message queues](../../../basics/06-building-blocks/05-message-queues.md) | The URL frontier is a set of queues |
| [Bloom filters](../../../advanced/03-storage-internals/03-bloom-filters.md) | "Have I already seen this URL?" at billions of URLs |
| [Object storage](../../../basics/06-building-blocks/06-object-storage.md) | Storing raw crawled pages |
| [Consistent hashing](../../../basics/05-distributed-systems-theory/03-consistent-hashing.md) | Assigning hosts to crawler workers |
| [Rate limiter](../../../basics/06-building-blocks/07-rate-limiter.md) | Politeness: not hammering one website |
| [Idempotency, retries & timeouts](../../../basics/05-distributed-systems-theory/04-idempotency-retries-timeouts.md) | Timeouts and retries on slow or flaky sites |

## Good to know

| Topic | Why you need it here |
|---|---|
| [Sharding & partitioning](../../../basics/04-databases/05-sharding-and-partitioning.md) | Partitioning the URL store |
| [Backpressure](../../../advanced/04-event-driven-architecture/05-backpressure.md) | Fetchers outpacing parsers |
| [Search engines & inverted index](../../../advanced/03-storage-internals/05-search-engines-and-inverted-index.md) | What happens to crawled pages next |
| [Caching](../../../basics/06-building-blocks/03-caching.md) | Caching DNS results and robots.txt |
| [Distributed locks](../../../advanced/01-consensus-and-coordination/04-distributed-locks.md) | Coordinating workers so a URL isn't crawled twice |

---

**Not in your notes yet:** content deduplication (SimHash / near-duplicate detection) and batch processing.
