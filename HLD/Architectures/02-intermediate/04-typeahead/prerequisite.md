# Typeahead / Autocomplete — Prerequisites

Study these before attempting the design. **Must know** first, then **Good to know**.

---

## Must know

| Topic | Why you need it here |
|---|---|
| [Latency vs throughput](../../../basics/03-core-scalability-concepts/02-latency-vs-throughput.md) | Suggestions must appear within ~100 ms of each keystroke |
| [Search engines & inverted index](../../../advanced/03-storage-internals/05-search-engines-and-inverted-index.md) | How search indexes work; prefix lookups |
| [Caching](../../../basics/06-building-blocks/03-caching.md) | Top suggestions per prefix are cached |
| [Sharding & partitioning](../../../basics/04-databases/05-sharding-and-partitioning.md) | Partitioning the suggestion data by prefix |
| [Hot keys & hot partitions](../../../advanced/07-multi-region-and-scale/04-hot-keys-and-hot-partitions.md) | Popular prefixes ("a", "how to") get huge traffic |
| [Stream processing](../../../advanced/04-event-driven-architecture/04-stream-processing.md) | Aggregating query frequencies to rank suggestions |

## Good to know

| Topic | Why you need it here |
|---|---|
| [CDN](../../../basics/06-building-blocks/04-cdn.md) | Caching suggestions at the edge |
| [Bloom filters](../../../advanced/03-storage-internals/03-bloom-filters.md) | Probabilistic counting (count-min / top-K) for trending queries |
| [Row vs columnar storage](../../../advanced/03-storage-internals/04-row-vs-columnar-storage.md) | Offline analysis of query logs |
| [Replication](../../../basics/04-databases/04-replication.md) | Read replicas for a read-heavy service |
| [API styles](../../../basics/02-client-server-and-apis/02-api-styles.md) | Designing the suggest endpoint |

---

**Not in your notes yet:** the trie data structure and batch processing (rebuilding the suggestion index offline).
