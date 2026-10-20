# Proximity Service (Yelp / Nearby Places) — Prerequisites

Study these before attempting the design. **Must know** first, then **Good to know**.

---

## Must know

| Topic | Why you need it here |
|---|---|
| [API styles](../../../basics/02-client-server-and-apis/02-api-styles.md) | Search-nearby API design |
| [SQL vs NoSQL](../../../basics/04-databases/01-sql-vs-nosql.md) | Storing businesses and their locations |
| [Indexing](../../../basics/04-databases/02-indexing.md) | Why a normal index can't answer "near me" efficiently |
| [Caching](../../../basics/06-building-blocks/03-caching.md) | Caching results per area |
| [Sharding & partitioning](../../../basics/04-databases/05-sharding-and-partitioning.md) | Partitioning by region |
| [Replication](../../../basics/04-databases/04-replication.md) | Read-heavy: many reads, few business updates |
| [Load balancer](../../../basics/06-building-blocks/01-load-balancer.md) | Spreading search traffic |
| [Latency vs throughput](../../../basics/03-core-scalability-concepts/02-latency-vs-throughput.md) | Results must be fast while the user is scrolling the map |

## Good to know

| Topic | Why you need it here |
|---|---|
| [Search engines & inverted index](../../../advanced/03-storage-internals/05-search-engines-and-inverted-index.md) | Text search on business names and categories |
| [Hot keys & hot partitions](../../../advanced/07-multi-region-and-scale/04-hot-keys-and-hot-partitions.md) | Dense cities get far more traffic |
| [CDN](../../../basics/06-building-blocks/04-cdn.md) | Serving photos and static data |
| [Geo-replication](../../../advanced/07-multi-region-and-scale/01-geo-replication.md) | Serving users worldwide |

---

**Not in your notes yet:** geospatial indexing (geohash, quadtree, S2) — the core of this design.
