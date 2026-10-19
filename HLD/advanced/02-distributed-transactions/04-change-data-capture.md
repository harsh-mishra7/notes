# Change Data Capture (CDC)

## Brief

**Change data capture is reading a database's own internal change log and turning every insert, update, and delete into a stream of events that other systems can consume.**

Every serious database already writes each change to a log before applying it — for crash recovery and for [replication](../../basics/04-databases/04-replication.md). CDC taps into that same log. Instead of your application saying "I changed X, let me also tell Elasticsearch / the cache / Kafka", a CDC tool **watches the database** and emits the change for you.

Because the log only contains committed changes, in commit order, CDC gives you a reliable, ordered feed without changing application code and without the [dual-write problem](./03-transactional-outbox.md).

---

## The problem: keeping other systems in sync with the DB

Your `products` table in Postgres is the source of truth. But the same data also lives in:

```
               ┌──► Redis cache          (must be invalidated on change)
 products ─────┼──► Elasticsearch        (search must show new price)
 (Postgres)    ├──► Data warehouse       (analytics)
               └──► Recommendation svc   (needs to know about new items)
```

The naive approach — the app writes to all of them:

```python
db.update(product)
cache.delete(product.id)        # what if this fails?
search.index(product)           # what if this times out?
warehouse.send(product)         # what if the app crashes before this line?
```

- Each extra write can fail independently → systems silently drift apart.
- Concurrent requests can apply writes in different orders → search shows the **old** price forever.
- Changes made **outside the app** (a migration, an admin running SQL, another service) are never propagated.
- Every new consumer means changing the app code.

---

## The analogy that makes it click

**A bank statement instead of asking the cashier.**

You could ask every cashier to phone your accountant each time they process one of your transactions — they'll forget, phone in the wrong order, or miss a branch. Or your accountant can just read your **bank statement**: a complete, ordered list of everything that actually happened, written by the bank itself.

CDC is reading the database's statement. It can't miss a change, because the database can't make a change without writing it there first.

---

## The vocabulary

| Term | Meaning |
|---|---|
| **Transaction log** | The DB's append-only record of changes: Postgres **WAL**, MySQL **binlog**, MongoDB **oplog** / change streams, SQL Server transaction log. |
| **Logical decoding** | Postgres feature that turns low-level WAL bytes into row-level changes (table, old row, new row). |
| **Replication slot** | Postgres object that remembers how far a consumer has read, so WAL isn't deleted until it's consumed. |
| **Binlog (ROW format)** | MySQL's log, which must be in row mode for CDC to see full row values. |
| **Snapshot** | An initial full copy of existing rows, taken before streaming new changes. |
| **Offset / LSN / GTID** | A position in the log; the connector stores it so it can resume after restarts. |
| **Change event** | One message: `{op, before, after, source, ts}`. |

---

## How CDC reads the log

```
 Application ──► INSERT/UPDATE/DELETE
                       │
                       ▼
             ┌───────────────────┐
             │     Database      │
             │  1. write to log  │──► WAL / binlog  (append-only, committed order)
             │  2. apply to table│          │
             └───────────────────┘          │  CDC connector reads it like a replica would
                                            ▼
                                   ┌────────────────┐
                                   │ CDC connector  │  (e.g. Debezium)
                                   └───────┬────────┘
                                           ▼
                             Kafka topic  "db.public.products"
                                           │
                   ┌───────────────────────┼─────────────────────┐
                   ▼                       ▼                     ▼
             Cache invalidator      Search indexer        Warehouse loader
```

### PostgreSQL: WAL + logical decoding

Postgres writes every change to the [write-ahead log](../03-storage-internals/02-write-ahead-log.md). By default the WAL is physical (page-level bytes). With logical decoding:

```
1. Set  wal_level = logical
2. Create a replication slot with an output plugin (pgoutput is built-in; wal2json/decoderbufs exist)
3. Connector streams row changes:  table=products op=UPDATE before={price:100} after={price:90}
4. Connector confirms the LSN it has processed → Postgres can recycle older WAL
```

### MySQL: the binlog

MySQL's binary log is what replicas read. A CDC connector **pretends to be a replica**:

```
1. Set  binlog_format = ROW   (and binlog_row_image = FULL for complete before/after)
2. Connector connects with replication privileges and reads binlog events
3. Tracks position by binlog file+offset or GTID
```

| | **Postgres** | **MySQL** | **MongoDB** |
|---|---|---|---|
| Log | WAL | Binlog | Oplog |
| CDC interface | Logical decoding + replication slot | Replica protocol, ROW binlog | Change streams |
| Position | LSN | File + offset / GTID | Resume token |

---

## Debezium + Kafka

**Debezium** is the most widely used open-source CDC tool. It runs as a set of source connectors on **Kafka Connect** and writes change events to Kafka topics (by default one topic per table).

A Debezium change event (simplified):

```json
{
  "op": "u",                                // c=create, u=update, d=delete, r=snapshot read
  "before": { "id": 7, "name": "Mouse", "price": 100 },
  "after":  { "id": 7, "name": "Mouse", "price": 90 },
  "source": { "db": "shop", "table": "products", "lsn": 23450192 },
  "ts_ms": 1760870400000
}
```

How it starts up:

```
First run:  consistent SNAPSHOT of existing rows (op = "r")
            ──► then switch to STREAMING from the log position the snapshot ended at
Restart:    read saved offset from Kafka ──► resume streaming, no gaps
```

Key properties:

- **Ordering per row:** the event key is the primary key, so all changes to product 7 go to the same partition, in commit order.
- **At-least-once:** after a crash, a few events may be re-sent (Debezium resumes from the last committed offset). Consumers should be idempotent.
- **Deletes** produce a delete event and (by default) a **tombstone** (null value) so Kafka log compaction can drop the key.

Alternatives: AWS DMS, Google Datastream, Maxwell (MySQL), Fivetran/Airbyte (ELT), and the DB's own native feeds (DynamoDB Streams, MongoDB change streams, Cosmos DB change feed).

---

## Use cases

### 1. Cache invalidation

```
UPDATE products SET price=90 WHERE id=7
      └─► CDC event ──► invalidator ──► DEL product:7 in Redis
```

No app code has to remember to invalidate, and changes made by scripts or other services are covered too. See [Caching](../../basics/06-building-blocks/03-caching.md).

### 2. Search indexing

```
products (Postgres) ──CDC──► Kafka ──► indexer ──► Elasticsearch
```

Because events arrive in commit order per key, the index converges to the latest value. See [Search engines](../03-storage-internals/05-search-engines-and-inverted-index.md).

### 3. Transactional outbox relay

CDC reads only the `outbox` table and routes each row to a topic — the low-latency, low-load way to implement the [outbox](./03-transactional-outbox.md). Debezium's **Outbox Event Router** does this out of the box.

### 4. Other common uses

| Use case | What CDC replaces |
|---|---|
| Streaming into a data warehouse / lake | Nightly batch dumps |
| Building [CQRS](../04-event-driven-architecture/03-cqrs.md) read models | App code writing to two models |
| Zero-downtime DB migrations (old DB → new DB) | Big-bang cutover |
| Audit log of every change | Triggers writing to audit tables |
| Breaking up a monolith (strangler) | New services polling the monolith's DB |

---

## CDC vs polling vs triggers

| | **Query polling** (`WHERE updated_at > ?`) | **DB triggers** | **Log-based CDC** |
|---|---|---|---|
| Captures deletes | ❌ Row is gone (unless soft deletes) | ✅ | ✅ |
| Captures every change | ❌ Two updates between polls → you see only the last | ✅ | ✅ |
| Needs schema changes | Needs `updated_at` column, index | Triggers + audit table | ❌ None |
| Load on DB | Repeated queries | Extra write inside **every** transaction | Low — reads the log |
| Latency | Poll interval | Immediate (but still need to ship it out) | Near real-time |
| Ordering | Clock-based, can miss rows with in-flight transactions | Per transaction | ✅ Exact commit order |
| Operational complexity | ✅ Lowest | Medium | ❌ Highest (connectors, slots, Kafka) |

---

## Where it's used

| System | How it uses CDC |
|---|---|
| **Debezium** (Red Hat) | Open-source CDC connectors for Postgres, MySQL, MongoDB, SQL Server, Oracle, and more, on Kafka Connect. |
| **LinkedIn Databus** | An early, influential log-based CDC system for keeping caches and search indexes in sync with the primary DB. |
| **Netflix DBLog** | Netflix's CDC framework, combining log streaming with chunked snapshots without locking tables. |
| **DynamoDB Streams** | Built-in CDC feed of item-level changes, commonly consumed by Lambda. |
| **AWS DMS** | Uses CDC to replicate and migrate databases with minimal downtime. |

---

## Gotchas

- **Replication slots can fill your disk.** A Postgres slot keeps WAL until the consumer confirms it. If Debezium is down for a day, WAL piles up. Monitor slot lag (and consider `max_slot_wal_keep_size`).
- **Schema changes** (adding/renaming columns) flow into events and can break consumers. Use a schema registry and treat the table shape as a contract — or publish through an outbox to decouple.
- **You expose your internal schema.** Raw table CDC couples consumers to your columns. For cross-team events, prefer the outbox table with deliberate event payloads.
- **Log retention is finite.** If the connector falls behind MySQL's binlog retention, it must re-snapshot.
- **Snapshots of huge tables take time** and load the DB; plan them (incremental snapshots help).
- **Failover:** after a primary failover, the replication slot / binlog position may not exist on the new primary — check your DB's support for slot failover.
- **Transactions get split:** one DB transaction touching 3 tables becomes 3 events on 3 topics; consumers don't see them as one atomic unit by default.
