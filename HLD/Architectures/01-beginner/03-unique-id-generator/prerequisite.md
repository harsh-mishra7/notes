# Unique ID Generator — Prerequisites

Study these before attempting the design. **Must know** first, then **Good to know**.

---

## Must know

| Topic | Why you need it here |
|---|---|
| [Vertical vs horizontal scaling](../../../basics/03-core-scalability-concepts/01-vertical-vs-horizontal-scaling.md) | Many servers must generate IDs without talking to each other |
| [Single point of failure](../../../basics/03-core-scalability-concepts/04-single-point-of-failure.md) | A single central counter is a single point of failure |
| [Latency vs throughput](../../../basics/03-core-scalability-concepts/02-latency-vs-throughput.md) | ID generation sits on every write path, so it must be near-instant |
| [Availability vs reliability](../../../basics/03-core-scalability-concepts/03-availability-vs-reliability.md) | If the ID service is down, nothing can be written |
| [Sharding & partitioning](../../../basics/04-databases/05-sharding-and-partitioning.md) | How IDs interact with shard keys; touches on ID generation schemes |
| [Time & clocks](../../../advanced/01-consensus-and-coordination/06-time-and-clocks.md) | Snowflake IDs embed timestamps; clocks drifting or jumping backwards break uniqueness |

## Good to know

| Topic | Why you need it here |
|---|---|
| [Indexing](../../../basics/04-databases/02-indexing.md) | Sequential vs random IDs and their effect on index inserts |
| [B-trees vs LSM trees](../../../advanced/03-storage-internals/01-b-trees-vs-lsm-trees.md) | Why random UUIDs fragment B-tree pages |
| [Leader election](../../../advanced/01-consensus-and-coordination/01-leader-election.md) | Assigning unique worker IDs and failing over a ticket server |
| [Replication](../../../basics/04-databases/04-replication.md) | Keeping a ticket-server counter durable |

---

**Not in your notes yet:** unique ID generation (UUID, ticket servers, Snowflake) has no dedicated note.
