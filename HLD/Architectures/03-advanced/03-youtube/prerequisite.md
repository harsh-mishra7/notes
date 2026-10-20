# YouTube / Netflix — Prerequisites

Study these before attempting the design. **Must know** first, then **Good to know**.

---

## Must know

| Topic | Why you need it here |
|---|---|
| [Object storage](../../../basics/06-building-blocks/06-object-storage.md) | Raw and transcoded videos live in object storage; covers transcoding basics |
| [CDN](../../../basics/06-building-blocks/04-cdn.md) | Almost all video bytes are served from the CDN |
| [Message queues](../../../basics/06-building-blocks/05-message-queues.md) | Upload → transcode job queue |
| [SQL vs NoSQL](../../../basics/04-databases/01-sql-vs-nosql.md) | Video metadata, users, comments |
| [Caching](../../../basics/06-building-blocks/03-caching.md) | Metadata and thumbnails |
| [Sharding & partitioning](../../../basics/04-databases/05-sharding-and-partitioning.md) | Partitioning metadata |
| [Latency vs throughput](../../../basics/03-core-scalability-concepts/02-latency-vs-throughput.md) | Throughput for streaming, latency for start time |
| [Load balancer](../../../basics/06-building-blocks/01-load-balancer.md) | Spreading API traffic |
| [Idempotency, retries & timeouts](../../../basics/05-distributed-systems-theory/04-idempotency-retries-timeouts.md) | Resumable, retried uploads |

## Good to know

| Topic | Why you need it here |
|---|---|
| [Stream processing](../../../advanced/04-event-driven-architecture/04-stream-processing.md) | Real-time view counts |
| [Row vs columnar storage](../../../advanced/03-storage-internals/04-row-vs-columnar-storage.md) | Analytics on watch history |
| [Hot keys & hot partitions](../../../advanced/07-multi-region-and-scale/04-hot-keys-and-hot-partitions.md) | A video going viral |
| [Search engines & inverted index](../../../advanced/03-storage-internals/05-search-engines-and-inverted-index.md) | Video search |
| [Geo-replication](../../../advanced/07-multi-region-and-scale/01-geo-replication.md) | Serving a global audience |
| [Backpressure](../../../advanced/04-event-driven-architecture/05-backpressure.md) | Transcoding backlog |
| [Saga pattern](../../../advanced/02-distributed-transactions/02-saga-pattern.md) | Upload → transcode → publish workflow |

---

**Not in your notes yet:** adaptive bitrate streaming (HLS / DASH) in depth — only touched on in the object storage note.
