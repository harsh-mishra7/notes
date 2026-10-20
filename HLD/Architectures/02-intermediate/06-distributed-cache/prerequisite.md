# Distributed Cache (Redis / Memcached) — Prerequisites

Study these before attempting the design. **Must know** first, then **Good to know**.

---

## Must know

| Topic | Why you need it here |
|---|---|
| [Caching](../../../basics/06-building-blocks/03-caching.md) | Eviction, TTLs, and caching patterns |
| [Consistent hashing](../../../basics/05-distributed-systems-theory/03-consistent-hashing.md) | Distributing keys across cache nodes |
| [Replication](../../../basics/04-databases/04-replication.md) | Replicas so a node failure doesn't lose data |
| [Hot keys & hot partitions](../../../advanced/07-multi-region-and-scale/04-hot-keys-and-hot-partitions.md) | One key getting most of the traffic |
| [Single point of failure](../../../basics/03-core-scalability-concepts/04-single-point-of-failure.md) | Avoiding a single cache node taking everything down |
| [Stateless vs stateful](../../../basics/02-client-server-and-apis/03-stateless-vs-stateful.md) | A cache is stateful by definition |
| [Consistency models](../../../basics/05-distributed-systems-theory/02-consistency-models.md) | Cache vs DB consistency |
| [CAP theorem](../../../basics/05-distributed-systems-theory/01-cap-theorem.md) | What the cache does during a network partition |

## Good to know

| Topic | Why you need it here |
|---|---|
| [Leader election](../../../advanced/01-consensus-and-coordination/01-leader-election.md) | Promoting a replica when a primary dies |
| [Gossip & failure detection](../../../advanced/01-consensus-and-coordination/05-gossip-and-failure-detection.md) | Cluster membership and failure detection (Redis Cluster) |
| [Quorums](../../../advanced/01-consensus-and-coordination/02-quorums.md) | Agreeing that a node is really down |
| [Write-ahead log](../../../advanced/03-storage-internals/02-write-ahead-log.md) | Persistence via an append-only file |
| [Geo-replication](../../../advanced/07-multi-region-and-scale/01-geo-replication.md) | Caches in multiple regions |
| [Availability vs reliability](../../../basics/03-core-scalability-concepts/03-availability-vs-reliability.md) | Cache uptime targets |
