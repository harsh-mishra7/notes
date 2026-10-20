# Dropbox / Google Drive — Prerequisites

Study these before attempting the design. **Must know** first, then **Good to know**.

---

## Must know

| Topic | Why you need it here |
|---|---|
| [Object storage](../../../basics/06-building-blocks/06-object-storage.md) | File blocks are stored in object storage |
| [SQL vs NoSQL](../../../basics/04-databases/01-sql-vs-nosql.md) | File and folder metadata |
| [ACID & transactions](../../../basics/04-databases/03-acid-and-transactions.md) | Metadata updates (move, rename) must be atomic |
| [Real-time communication](../../../basics/01-networking-fundamentals/05-realtime-communication.md) | Pushing "file changed" to other devices |
| [Message queues](../../../basics/06-building-blocks/05-message-queues.md) | Sync notifications |
| [Idempotency, retries & timeouts](../../../basics/05-distributed-systems-theory/04-idempotency-retries-timeouts.md) | Retried and resumed block uploads |
| [Caching](../../../basics/06-building-blocks/03-caching.md) | Metadata caching |
| [CDN](../../../basics/06-building-blocks/04-cdn.md) | Fast downloads of popular shared files |

## Good to know

| Topic | Why you need it here |
|---|---|
| [Change data capture](../../../advanced/02-distributed-transactions/04-change-data-capture.md) | Turning metadata changes into sync events |
| [Time & clocks](../../../advanced/01-consensus-and-coordination/06-time-and-clocks.md) | Detecting conflicting edits across devices |
| [Consistency models](../../../basics/05-distributed-systems-theory/02-consistency-models.md) | What each device sees and when |
| [Authentication & authorization](../../../basics/02-client-server-and-apis/04-authentication-and-authorization.md) | Sharing and permissions |
| [Sharding & partitioning](../../../basics/04-databases/05-sharding-and-partitioning.md) | Partitioning metadata by user |
| [Geo-replication](../../../advanced/07-multi-region-and-scale/01-geo-replication.md) | Global users |
| [Disaster recovery (RPO / RTO)](../../../advanced/07-multi-region-and-scale/03-disaster-recovery-rpo-rto.md) | Never losing a user's files |

---

**Not in your notes yet:** file chunking & content-addressed block deduplication, and sync conflict resolution.
