# Chat System (WhatsApp) — Prerequisites

Study these before attempting the design. **Must know** first, then **Good to know**.

---

## Must know

| Topic | Why you need it here |
|---|---|
| [Real-time communication](../../../basics/01-networking-fundamentals/05-realtime-communication.md) | WebSockets for instant message delivery |
| [Stateless vs stateful](../../../basics/02-client-server-and-apis/03-stateless-vs-stateful.md) | Chat servers hold open connections, so they're stateful |
| [Load balancer](../../../basics/06-building-blocks/01-load-balancer.md) | Routing long-lived connections |
| [Consistent hashing](../../../basics/05-distributed-systems-theory/03-consistent-hashing.md) | Finding which server holds a user's connection |
| [Message queues](../../../basics/06-building-blocks/05-message-queues.md) | Fanning messages out to recipients and group members |
| [SQL vs NoSQL](../../../basics/04-databases/01-sql-vs-nosql.md) | Choosing a store for a huge, append-heavy message history |
| [B-trees vs LSM trees](../../../advanced/03-storage-internals/01-b-trees-vs-lsm-trees.md) | Why write-heavy message stores use LSM trees |
| [Time & clocks](../../../advanced/01-consensus-and-coordination/06-time-and-clocks.md) | Ordering messages within a conversation |
| [Idempotency, retries & timeouts](../../../basics/05-distributed-systems-theory/04-idempotency-retries-timeouts.md) | A resent message must not show up twice |
| [Caching](../../../basics/06-building-blocks/03-caching.md) | Online / last-seen presence |

## Good to know

| Topic | Why you need it here |
|---|---|
| [Sharding & partitioning](../../../basics/04-databases/05-sharding-and-partitioning.md) | Partitioning messages by conversation |
| [Replication](../../../basics/04-databases/04-replication.md) | Message durability |
| [Consistency models](../../../basics/05-distributed-systems-theory/02-consistency-models.md) | Read-your-writes for your own messages |
| [Authentication & authorization](../../../basics/02-client-server-and-apis/04-authentication-and-authorization.md) | Authenticating WebSocket connections |
| [Object storage](../../../basics/06-building-blocks/06-object-storage.md) | Images, videos, and voice notes |
| [CDN](../../../basics/06-building-blocks/04-cdn.md) | Serving media attachments |
| [Geo-replication](../../../advanced/07-multi-region-and-scale/01-geo-replication.md) | Users chatting across continents |

---

**Not in your notes yet:** end-to-end encryption. Study the Notification System first — offline users get push notifications.
