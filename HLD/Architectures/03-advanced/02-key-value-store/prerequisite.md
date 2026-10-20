# Key-Value Store (Dynamo-style) — Prerequisites

Study these before attempting the design. **Must know** first, then **Good to know**.

---

## Must know

| Topic | Why you need it here |
|---|---|
| [CAP theorem](../../../basics/05-distributed-systems-theory/01-cap-theorem.md) | Choosing availability vs consistency |
| [Consistency models](../../../basics/05-distributed-systems-theory/02-consistency-models.md) | Eventual consistency and its guarantees |
| [Consistent hashing](../../../basics/05-distributed-systems-theory/03-consistent-hashing.md) | Partitioning keys across nodes |
| [Replication](../../../basics/04-databases/04-replication.md) | Replicating each key to N nodes |
| [Quorums](../../../advanced/01-consensus-and-coordination/02-quorums.md) | R + W > N, sloppy quorums, hinted handoff, Merkle trees |
| [Gossip & failure detection](../../../advanced/01-consensus-and-coordination/05-gossip-and-failure-detection.md) | Membership and failure detection without a master |
| [Time & clocks](../../../advanced/01-consensus-and-coordination/06-time-and-clocks.md) | Vector clocks for conflicting versions |
| [B-trees vs LSM trees](../../../advanced/03-storage-internals/01-b-trees-vs-lsm-trees.md) | The storage engine on each node |
| [Write-ahead log](../../../advanced/03-storage-internals/02-write-ahead-log.md) | Durability on each node |
| [Bloom filters](../../../advanced/03-storage-internals/03-bloom-filters.md) | Skipping SSTables that don't contain a key |

## Good to know

| Topic | Why you need it here |
|---|---|
| [Raft & Paxos](../../../advanced/01-consensus-and-coordination/03-raft-and-paxos.md) | The strongly consistent alternative (etcd, Spanner) |
| [Leader election](../../../advanced/01-consensus-and-coordination/01-leader-election.md) | Leader-based vs leaderless designs |
| [Hot keys & hot partitions](../../../advanced/07-multi-region-and-scale/04-hot-keys-and-hot-partitions.md) | Skewed key popularity |
| [Sharding & partitioning](../../../basics/04-databases/05-sharding-and-partitioning.md) | Rebalancing when nodes join or leave |
| [Active-active vs active-passive](../../../advanced/07-multi-region-and-scale/02-active-active-vs-active-passive.md) | Multi-region writes |
| [Disaster recovery (RPO / RTO)](../../../advanced/07-multi-region-and-scale/03-disaster-recovery-rpo-rto.md) | Backups and recovery targets |
