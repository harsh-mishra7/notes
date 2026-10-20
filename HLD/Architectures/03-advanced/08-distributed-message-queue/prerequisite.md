# Distributed Message Queue (Kafka) — Prerequisites

Study these before attempting the design. **Must know** first, then **Good to know**.

---

## Must know

| Topic | Why you need it here |
|---|---|
| [Message queues](../../../basics/06-building-blocks/05-message-queues.md) | Queue vs pub/sub semantics |
| [Kafka internals](../../../advanced/04-event-driven-architecture/01-kafka-internals.md) | The reference design: partitions, offsets, consumer groups |
| [Write-ahead log](../../../advanced/03-storage-internals/02-write-ahead-log.md) | A topic partition is an append-only log |
| [Replication](../../../basics/04-databases/04-replication.md) | Replicating partitions |
| [Leader election](../../../advanced/01-consensus-and-coordination/01-leader-election.md) | One leader per partition |
| [Quorums](../../../advanced/01-consensus-and-coordination/02-quorums.md) | In-sync replicas and acks |
| [Sharding & partitioning](../../../basics/04-databases/05-sharding-and-partitioning.md) | Partitioning topics |
| [Exactly-once semantics](../../../advanced/02-distributed-transactions/05-exactly-once-semantics.md) | Delivery guarantees |
| [Idempotency, retries & timeouts](../../../basics/05-distributed-systems-theory/04-idempotency-retries-timeouts.md) | Idempotent producers |

## Good to know

| Topic | Why you need it here |
|---|---|
| [Raft & Paxos](../../../advanced/01-consensus-and-coordination/03-raft-and-paxos.md) | Controller consensus (KRaft / ZooKeeper) |
| [Backpressure](../../../advanced/04-event-driven-architecture/05-backpressure.md) | Slow consumers |
| [Service discovery](../../../advanced/05-microservices-patterns/02-service-discovery.md) | Clients finding brokers |
| [Hot keys & hot partitions](../../../advanced/07-multi-region-and-scale/04-hot-keys-and-hot-partitions.md) | Skewed partitions |
| [Geo-replication](../../../advanced/07-multi-region-and-scale/01-geo-replication.md) | Cross-region mirroring |
| [Disaster recovery (RPO / RTO)](../../../advanced/07-multi-region-and-scale/03-disaster-recovery-rpo-rto.md) | Retention and recovery |
