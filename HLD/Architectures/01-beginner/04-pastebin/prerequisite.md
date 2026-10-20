# Pastebin — Prerequisites

Study these before attempting the design. **Must know** first, then **Good to know**.

---

## Must know

| Topic | Why you need it here |
|---|---|
| [Client-server model](../../../basics/02-client-server-and-apis/01-client-server-model.md) | Basic create / read flow for a paste |
| [HTTP / HTTPS](../../../basics/01-networking-fundamentals/03-http-https.md) | Serving raw text and handling expired pastes (404 / 410) |
| [API styles](../../../basics/02-client-server-and-apis/02-api-styles.md) | Designing the create and fetch APIs |
| [SQL vs NoSQL](../../../basics/04-databases/01-sql-vs-nosql.md) | Metadata in a DB; choosing the store |
| [Object storage](../../../basics/06-building-blocks/06-object-storage.md) | Paste content belongs in object storage, not the DB |
| [Indexing](../../../basics/04-databases/02-indexing.md) | Looking up a paste by its key |
| [Caching](../../../basics/06-building-blocks/03-caching.md) | Popular pastes are read far more than written |
| [Load balancer](../../../basics/06-building-blocks/01-load-balancer.md) | Spreading traffic across stateless app servers |
| [Vertical vs horizontal scaling](../../../basics/03-core-scalability-concepts/01-vertical-vs-horizontal-scaling.md) | Scaling the read-heavy app tier |

## Good to know

| Topic | Why you need it here |
|---|---|
| [CDN](../../../basics/06-building-blocks/04-cdn.md) | Serving popular pastes from the edge |
| [Rate limiter](../../../basics/06-building-blocks/07-rate-limiter.md) | Stopping spam and abuse |
| [Authentication & authorization](../../../basics/02-client-server-and-apis/04-authentication-and-authorization.md) | Private and unlisted pastes |
| [Sharding & partitioning](../../../basics/04-databases/05-sharding-and-partitioning.md) | Partitioning metadata as it grows |
| [Replication](../../../basics/04-databases/04-replication.md) | Read replicas and durability |
| [Availability vs reliability](../../../basics/03-core-scalability-concepts/03-availability-vs-reliability.md) | Expected uptime for a read-mostly service |

---

**Not in your notes yet:** unique ID generation (see the Unique ID Generator case study) and TTL-based expiry/cleanup.
