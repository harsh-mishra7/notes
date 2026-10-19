# Row vs Columnar Storage

## Brief

**Row storage keeps all the columns of one row together on disk; columnar storage keeps all the values of one column together.**

Same table, same data — just laid out differently. That layout decides which queries are fast. Row stores are great at "fetch or update this one order" (OLTP). Column stores are great at "sum revenue across 2 billion orders grouped by country" (OLAP), because they only read the columns the query touches and those columns compress extremely well.

This is why your app runs on Postgres or MySQL, but your analytics run on ClickHouse, BigQuery, Snowflake, or Redshift.

---

## The problem: analytics on a row store reads everything

An `orders` table has 30 columns and 2 billion rows (~1 TB). The analytics team asks:

```sql
SELECT country, SUM(amount)
FROM orders
WHERE created_at >= '2026-01-01'
GROUP BY country;
```

This query needs **3 columns out of 30**.

```
Row store:     must read every page → every page contains all 30 columns
               → reads ~1 TB to use ~100 GB of it                     ❌

Column store:  reads only the country, amount, created_at files
               → ~100 GB, then compressed ~10× → ~10 GB from disk      ✅
```

That's the difference between a query that takes 20 minutes and one that takes seconds.

---

## The analogy that makes it click

**A stack of filled-in forms vs a spreadsheet split into columns.**

- **Row store = a stack of paper forms.** Each form holds one customer's name, city, age, and spend. Want everything about customer #42? Pull one form. ✅ Want the average age of all customers? Flip through *every* form and read just one field from each. ❌
- **Column store = one sheet per field.** One long sheet lists every age, another every city. Average age? Read one sheet top to bottom. ✅ Want everything about customer #42? Go to every sheet and find line 42. ❌

---

## The vocabulary

| Term | Meaning |
|---|---|
| **OLTP** | Online Transaction Processing — many small reads/writes of individual rows (checkout, login). |
| **OLAP** | Online Analytical Processing — few big queries scanning millions/billions of rows (dashboards, reports). |
| **Row-oriented** | Values of one row stored contiguously. |
| **Column-oriented** | Values of one column stored contiguously. |
| **Encoding / compression** | Storing a column in fewer bytes (RLE, dictionary, delta, then LZ4/ZSTD). |
| **Vectorized execution** | Processing a batch of values (e.g. 1,024) per operator call instead of one row at a time. |
| **Predicate pushdown** | Pushing `WHERE` filters down to the storage layer to skip data early. |
| **Data warehouse** | An analytics database built for OLAP, usually columnar. |

---

## The two layouts

Table:

| id | name | country | amount |
|---|---|---|---|
| 1 | Asha | IN | 500 |
| 2 | Ben | US | 120 |
| 3 | Chen | IN | 900 |
| 4 | Dev | IN | 300 |

```
ROW LAYOUT (one page holds whole rows)

 page: [1,Asha,IN,500][2,Ben,US,120][3,Chen,IN,900][4,Dev,IN,300]


COLUMN LAYOUT (one file/chunk per column)

 id:       [1, 2, 3, 4]
 name:     [Asha, Ben, Chen, Dev]
 country:  [IN, US, IN, IN]
 amount:   [500, 120, 900, 300]
```

Row *i* is reconstructed by taking position *i* from each column.

| Operation | Row store | Column store |
|---|---|---|
| `SELECT * WHERE id = 3` | ✅ One page read | ❌ One read per column |
| `INSERT` one row | ✅ Append to one page | ❌ Touch every column file |
| `UPDATE` one row | ✅ In place | ❌ Expensive (often rewrite/merge) |
| `SUM(amount)` over all rows | ❌ Reads every column | ✅ Reads one column |
| Compression ratio | Low–medium | ✅ High (5–10×+ typical) |
| Best for | OLTP | OLAP |

---

## Why columns compress so well

A column holds values of **one type** that are often **similar or repeated**. Mixed rows don't.

### Run-length encoding (RLE)
Store "value × count" for repeated runs. Brilliant on **sorted** columns.

```
country (sorted): IN IN IN IN IN IN US US US UK UK
RLE:              (IN,6) (US,3) (UK,2)
```

### Dictionary encoding
Replace repeated strings with small integer codes.

```
dictionary: 0=IN, 1=US, 2=UK
country:    IN US IN IN UK  →  0 1 0 0 2      (2 bits each instead of 2+ bytes)
```

Queries can even run on the codes directly: `WHERE country = 'IN'` becomes `WHERE code = 0`.

### Delta / bit-packing
Store differences between neighbors, then pack into as few bits as needed.

```
timestamps: 1700000000, 1700000060, 1700000120  →  base + deltas 0, 60, 60
```

(See [Time-Series Databases](06-time-series-databases.md) for delta-of-delta and Gorilla encoding.)

After encoding, a general-purpose compressor (LZ4, ZSTD, Snappy) squeezes more. Less data on disk = less I/O = faster scans. Compression in column stores is a **speed** feature, not just a storage one.

---

## Vectorized scans

Old-style engines process **one row at a time** through every operator: lots of function calls, branches, and cache misses per row.

Column engines process **a batch of values from one column** in a tight loop:

```
Row-at-a-time:                         Vectorized:
for row in rows:                       for batch in column_chunks(amount, 1024):
    if row.country == 'IN':                mask = batch_country == 'IN'   ← SIMD compare
        total += row.amount                total += sum(batch_amount[mask]) ← SIMD add
```

Why it's faster:
- Values are contiguous in memory → **CPU cache friendly**.
- Same operation on many values → **SIMD** instructions (one instruction, 8–16 values).
- Fewer function calls and branches per value.

**Late materialization:** filter on `country` first, get matching positions, and only *then* fetch `amount` for those positions. Never build full rows you'll throw away.

---

## Skipping data without reading it

Columnar files store **min/max statistics** per chunk. A filter like `created_at >= '2026-01-01'` can skip whole chunks whose max is older.

```
chunk 1: created_at min=2024-01-02 max=2024-06-30   → skip
chunk 2: created_at min=2025-07-01 max=2025-12-31   → skip
chunk 3: created_at min=2026-01-01 max=2026-03-31   → READ
```

This works best when data is **sorted or clustered** by the filtered column — that's what sort keys (Redshift, ClickHouse `ORDER BY`) and clustering keys (Snowflake, BigQuery) are for. It plays the role [indexes](../../basics/04-databases/02-indexing.md) play in a row store.

---

## Parquet: columnar as a file format

**Apache Parquet** is an open columnar file format, the default for data lakes on [object storage](../../basics/06-building-blocks/06-object-storage.md) (S3, GCS).

```
 events.parquet
 ┌────────────────────────────────────────┐
 │ Row group 1 (e.g. ~128 MB of rows)     │
 │   column chunk: user_id  [pages...]    │
 │   column chunk: country  [pages...]    │
 │   column chunk: amount   [pages...]    │
 │ Row group 2                            │
 │   ...                                  │
 │ Footer: schema + min/max stats per     │
 │         column chunk + offsets         │
 └────────────────────────────────────────┘
```

A reader opens the footer, decides which row groups and columns it needs, and fetches only those byte ranges. Spark, Trino/Presto, Athena, DuckDB, Snowflake, BigQuery and others can read Parquet. **ORC** is a similar format from the Hive ecosystem. Table formats like **Apache Iceberg** and **Delta Lake** add transactions and schema evolution on top of Parquet files.

---

## Where it's used

| System | How it uses columnar storage |
|---|---|
| **ClickHouse** | Open-source columnar DB; MergeTree tables sorted by `ORDER BY` key, sparse primary index, very fast vectorized scans. Popular for real-time analytics and logs. |
| **Google BigQuery** | Serverless warehouse; columnar storage format (Capacitor) with storage and compute separated; you pay per bytes scanned — so selecting fewer columns literally costs less. |
| **Amazon Redshift** | Columnar MPP warehouse; sort keys and distribution keys control data skipping and data placement across nodes. |
| **Snowflake** | Data stored in compressed columnar micro-partitions on cloud object storage; independent compute clusters ("virtual warehouses") scale separately from storage. |
| **DuckDB** | In-process columnar analytics engine ("SQLite for analytics"); queries Parquet files directly. |
| **Apache Druid, Apache Pinot** | Columnar real-time OLAP for user-facing dashboards. |
| **PostgreSQL, MySQL** | Row stores — the OLTP side. Extensions/forks add columnar options. |

Typical architecture:

```
 App ──► Postgres (row, OLTP) ──CDC / ETL──► Warehouse (columnar, OLAP) ──► Dashboards
```

The pipe in the middle is often [Change Data Capture](../02-distributed-transactions/04-change-data-capture.md) or batch ETL.

---

## Gotchas

- **`SELECT *` kills columnar performance** — and in BigQuery, your bill. Name only the columns you need.
- **Single-row writes are slow.** Column stores want **batch inserts** (thousands of rows at once). Inserting one row at a time into ClickHouse creates tons of tiny parts and is a classic mistake.
- **Updates and deletes are expensive.** Many column stores implement them as background rewrites or "mark deleted" bitmaps. Design for append-mostly data.
- **"Wide-column" ≠ columnar.** Cassandra and HBase are called wide-column stores but are not analytics column stores; Cassandra stores data by partition/row, not column-by-column.
- **Sort order is everything.** Compression and data skipping depend on choosing the right sort/cluster key for your common filters.
- **Too many small files.** In data lakes, thousands of tiny Parquet files hurt performance — compact them into larger files.

---

## Trade-offs

| | Row store | Column store |
|---|---|---|
| Point lookups by key | ✅ | ❌ |
| High-rate single-row writes/updates | ✅ | ❌ |
| Scanning few columns over many rows | ❌ | ✅ |
| Compression | Medium | ✅ High |
| Transactions (ACID per row) | ✅ Mature | Limited / batch oriented |
| Typical latency target | Milliseconds per request | Seconds per big query (sub-second for some) |

Hybrid (**HTAP**) systems — e.g. TiDB with TiFlash, SingleStore — keep both a row and a columnar copy to serve both workloads, at the cost of extra complexity.

Related: [B-Trees vs LSM Trees](01-b-trees-vs-lsm-trees.md) · [SQL vs NoSQL](../../basics/04-databases/01-sql-vs-nosql.md) · [Stream Processing](../04-event-driven-architecture/04-stream-processing.md)
