# News Feed — Prerequisites

Study these before attempting the design. **Must know** first, then **Good to know**.

---

## Must know

| Topic | Why you need it here |
|---|---|
| [Normalization vs denormalization](../../../basics/04-databases/06-normalization-vs-denormalization.md) | Feeds are precomputed (denormalized) for fast reads |
| [Caching](../../../basics/06-building-blocks/03-caching.md) | Each user's feed is served from cache |
| [Message queues](../../../basics/06-building-blocks/05-message-queues.md) | Fan-out workers push new posts into followers' feeds |
| [Hot keys & hot partitions](../../../advanced/07-multi-region-and-scale/04-hot-keys-and-hot-partitions.md) | The celebrity problem: one post, millions of followers |
| [CQRS](../../../advanced/04-event-driven-architecture/03-cqrs.md) | Separate write path (posts) from read model (feeds) |
| [Sharding & partitioning](../../../basics/04-databases/05-sharding-and-partitioning.md) | Partitioning posts and feeds by user |
| [API styles](../../../basics/02-client-server-and-apis/02-api-styles.md) | Cursor-based pagination for infinite scroll |
| [CAP theorem](../../../basics/05-distributed-systems-theory/01-cap-theorem.md) | Feeds can be slightly stale; that's acceptable |

## Good to know

| Topic | Why you need it here |
|---|---|
| [Consistency models](../../../basics/05-distributed-systems-theory/02-consistency-models.md) | Seeing your own post immediately |
| [Object storage](../../../basics/06-building-blocks/06-object-storage.md) | Photos and videos in posts |
| [CDN](../../../basics/06-building-blocks/04-cdn.md) | Serving media |
| [Backpressure](../../../advanced/04-event-driven-architecture/05-backpressure.md) | Fan-out spikes when a big account posts |
| [Kafka internals](../../../advanced/04-event-driven-architecture/01-kafka-internals.md) | The post event stream |
| [Replication](../../../basics/04-databases/04-replication.md) | Read replicas for the social graph |

---

**Not in your notes yet:** feed ranking / recommendation.
