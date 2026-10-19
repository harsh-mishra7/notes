# Time-Series Databases

## Brief

**A time-series database (TSDB) is a database built for data points stamped with time — like CPU usage every 10 seconds — where writes are constant appends and reads are aggregates over time ranges.**

Metrics, sensor readings, stock ticks, and app telemetry all look the same: `(series, timestamp, value)`, arriving nonstop, almost never updated, queried as "average over the last hour, per host." A general-purpose database can store this, but it wastes space and slows down at millions of points per second.

TSDBs win by exploiting the shape of the data: **partition by time, compress neighboring points aggressively, and delete old data by dropping whole chunks.**

---

## The problem: metrics at scale break a normal table

10,000 servers × 200 metrics each × one sample every 10 s:

```
 2,000,000 series  ×  6 samples/min  =  12,000,000 points/min  ≈  200,000 writes/sec
 per day: ~17 billion points

 Naive Postgres row: (metric_name TEXT, host TEXT, ts TIMESTAMP, value DOUBLE)
   ~50–100 bytes per row with overhead  →  ~1–2 TB per day   ❌
   B-tree index on (metric, host, ts) updated 200k times/sec  ❌
   DELETE WHERE ts < now() - 30d  → billions of row deletes, bloat  ❌
```

A TSDB stores the same data at roughly **1–2 bytes per point** and deletes old data by dropping files.

---

## The analogy that makes it click

**A ship's logbook, one notebook per week.**

- Entries are only ever **added at the end**, in time order. Nobody edits last Tuesday's entry.
- Each week gets **its own notebook** (time partition). Looking up "last Thursday" means opening one notebook.
- Instead of writing the full date and time on every line, the clerk writes "+10 s" — the **difference** from the previous line (delta compression).
- Old notebooks get **summarized** ("average speed per day") and the detailed ones are thrown away (downsampling + retention).

---

## The vocabulary

| Term | Meaning |
|---|---|
| **Series** | One unique stream of points, identified by metric name + labels: `cpu_usage{host="web-1", core="0"}`. |
| **Sample / point** | One `(timestamp, value)` in a series. |
| **Labels / tags** | Key-value pairs that identify a series (`host`, `region`). |
| **Cardinality** | Number of unique series. |
| **Chunk / block** | A time-bounded piece of storage (e.g. 2 hours of data). |
| **Retention** | How long data is kept before deletion. |
| **Downsampling / rollup** | Replacing raw points with coarser aggregates (1-min avg → 1-hour avg). |
| **Scrape** | Prometheus's pull model: fetch metrics from each target every N seconds. |

---

## The workload shape

| Property | Time-series | Typical OLTP |
|---|---|---|
| Writes | Constant, high-rate, **append-only** | Mixed inserts/updates |
| Updates / deletes | Almost never (except bulk expiry) | Common |
| Write order | Mostly in time order | Random keys |
| Reads | Ranges + aggregates (`avg`, `p99`, `rate`) over recent time | Point lookups |
| Data value over time | Recent = hot, old = rarely read | Uniform |
| Volume | Grows forever without retention | Grows with users |

Every design choice below comes from this table.

---

## Time-based partitioning

Split data into chunks by time. Each chunk covers a fixed window.

```
 time ───────────────────────────────────────────────────────────►
 ┌──────────┐┌──────────┐┌──────────┐┌──────────┐┌──────────────┐
 │ 00:00-02 ││ 02:00-04 ││ 04:00-06 ││ 06:00-08 ││ 08:00-now    │
 │ on disk, ││ on disk  ││ on disk  ││ on disk  ││ HEAD: in RAM │
 │ immutable││          ││          ││          ││ + WAL        │
 └──────────┘└──────────┘└──────────┘└──────────┘└──────────────┘
      ▲                                                 ▲
  drop the whole file                          all new writes land here
  when retention expires
```

Why this works so well:
- **Writes** only touch the newest chunk — it stays small and hot in memory.
- **Queries** for "last 1 hour" open only 1–2 chunks.
- **Retention** = delete a whole chunk/file. No row-by-row deletes, no bloat.
- Old chunks are **immutable**, so they can be compressed heavily and moved to cheaper storage.

This is the same idea as range partitioning in [Sharding and Partitioning](../../basics/04-databases/05-sharding-and-partitioning.md), and the time-window compaction in [LSM trees](01-b-trees-vs-lsm-trees.md).

---

## Compression: delta, delta-of-delta, and Gorilla

Facebook's **Gorilla** paper (2015) introduced the encoding most metric TSDBs now borrow. It takes a raw 16-byte point (8-byte timestamp + 8-byte float) down to about **1.37 bytes** on average for their data.

### Timestamps: delta-of-delta

Samples usually arrive at a regular interval. So the *difference between differences* is almost always zero.

```
 timestamps:      1000   1010   1020   1030   1041   1051
 delta:                   10     10     10     11     10
 delta-of-delta:                  0      0      1     -1

 0 → stored as a single '0' bit
 small values → a few bits
```

A perfectly regular series costs **1 bit per timestamp**.

### Values: XOR with the previous value

Consecutive float values are usually equal or close, so their bit patterns share most bits.

```
 value  12.0   →  01000000 00101000 00000000 ... (64 bits, store fully)
 value  12.0   →  XOR with prev = 0              → store single '0' bit
 value  12.5   →  XOR with prev = 00000000 00000001 0000...  (one bit differs)
                  → store only the few "meaningful" bits + their position
```

| Data | Raw size | Gorilla-style |
|---|---|---|
| Regular timestamps | 8 bytes | ~1 bit |
| Unchanged value (gauge flat) | 8 bytes | 1 bit |
| Slowly changing value | 8 bytes | a few bits to ~2 bytes |

Counters and integers can also use plain delta + bit-packing. For columnar-backed TSDBs, see dictionary/RLE in [Row vs Columnar Storage](04-row-vs-columnar-storage.md).

---

## Downsampling and retention

Nobody needs 10-second CPU resolution from 2 years ago.

```
 Raw (10 s)     keep 15 days
     │ rollup: avg/min/max/count per 5 min
     ▼
 5-min          keep 90 days
     │ rollup per 1 hour
     ▼
 1-hour         keep 2 years
```

- Store **min, max, sum, count** (not just avg) so you can still compute correct averages and spot spikes after rollup.
- Percentiles can't be averaged — keep histograms or sketches if you need p99 over old data.
- Queries automatically pick the coarsest resolution that fits the time range (a 1-year graph doesn't need 3 million points per line).

---

## The high-cardinality problem

Each unique combination of labels is a **new series**. The number of series is the **product** of label values:

```
 http_requests_total{service, endpoint, status, region}
     20 services × 50 endpoints × 5 statuses × 4 regions = 20,000 series   ✅ fine

 add label user_id (1,000,000 users):
     20,000 × 1,000,000 = 20,000,000,000 series                           ❌ explodes
```

Why it hurts:
- Each active series has **in-memory state** (index entry + open chunk). Memory blows up.
- The **label index** (label → series IDs, itself an inverted index like [search engines](05-search-engines-and-inverted-index.md)) grows huge; queries matching many series get slow.
- Each series compresses well, but millions of short, sparse series don't.

**Rules of thumb:**
- ❌ Never use unbounded values as labels: user IDs, request IDs, emails, full URLs with IDs, timestamps.
- ✅ Use bounded dimensions: service, region, status code, endpoint *template* (`/users/:id`).
- Put per-request detail into **logs or traces**, not metrics ([Logs, Metrics, Traces](../06-reliability-and-observability/02-logs-metrics-traces.md)).

---

## Prometheus vs InfluxDB vs TimescaleDB

| | **Prometheus** | **InfluxDB** | **TimescaleDB** |
|---|---|---|---|
| What it is | Monitoring system + embedded TSDB | Purpose-built TSDB | Extension on PostgreSQL |
| Ingestion | **Pull** (scrapes `/metrics` endpoints); push via Pushgateway / remote write | Push (line protocol over HTTP) | SQL `INSERT` / `COPY` |
| Storage | In-memory head + WAL; 2-hour blocks compacted into larger ones; Gorilla-style chunks | TSM engine (LSM-like) in 1.x/2.x; 3.x rebuilt on Apache Arrow + Parquet | **Hypertables** auto-partitioned into time **chunks**; native compression turns old chunks columnar |
| Query language | PromQL | InfluxQL / Flux / SQL (3.x) | Full SQL (joins with your other tables!) |
| Retention | Local retention by time/size (default 15 days) | Per-bucket retention policies | `drop_chunks` / retention policies |
| Downsampling | Recording rules; long-term systems like **Thanos** add downsampling | Tasks / continuous queries | **Continuous aggregates** |
| Clustering | Single node by design; scale with Thanos, Cortex, Mimir | Clustered in enterprise/cloud editions | Postgres replication; multi-node options |
| Best for | Infrastructure & service monitoring + alerting | IoT, app metrics, events | Teams that want time series *and* relational SQL in one DB |

Others you'll hear: **VictoriaMetrics**, **M3** (Uber), **QuestDB**, **Graphite**, **Amazon Timestream**, and **ClickHouse** used as a metrics/log store.

---

## Where it's used

| System | How it uses a TSDB |
|---|---|
| **Kubernetes monitoring** | Prometheus scrapes node/pod metrics; Grafana dashboards; Alertmanager pages on-call. See [SLI, SLO, Error Budgets](../06-reliability-and-observability/01-sli-slo-error-budgets.md). |
| **Facebook (Gorilla)** | In-memory cache of recent monitoring data, built to make dashboards fast. |
| **IoT platforms** | Millions of sensors pushing readings every few seconds. |
| **Fintech** | Price ticks, order-book snapshots, risk metrics over time. |
| **Product analytics** | Event counts per minute, retention curves (often in columnar stores instead). |

---

## Gotchas

- **Cardinality is the #1 way to kill a TSDB.** One bad label can take down Prometheus with OOM. Monitor series count.
- **Out-of-order and late data.** Many engines expect roughly increasing timestamps per series; very late points may be rejected or need special handling.
- **Counters reset.** On process restart a counter drops to 0. Use `rate()`/`increase()`-style functions that handle resets, not raw differences.
- **Averages of averages lie.** Rollups must keep sum and count; percentiles need histograms.
- **Prometheus is not long-term storage** by default. Plan remote write to Thanos/Mimir/etc. for months of history.
- **Not for business records.** Metrics can be sampled, rolled up, and dropped — never put billing data only in a TSDB.

---

## Trade-offs

| Choice | Gain | Cost |
|---|---|---|
| Short scrape interval (5 s vs 60 s) | Finer detail, faster alerts | 12× more data |
| Long raw retention | Investigate old incidents in detail | Storage + slower queries |
| Purpose-built TSDB | Best compression and ingest rate | Another system, new query language |
| Postgres + TimescaleDB | SQL + joins, one database to run | Lower ceiling than specialized engines at extreme scale |
| More labels | Richer slicing | Cardinality explosion |

Related: [Write-Ahead Log](02-write-ahead-log.md) · [Bloom Filters](03-bloom-filters.md) · [Stream Processing](../04-event-driven-architecture/04-stream-processing.md) · [Hot Keys and Hot Partitions](../07-multi-region-and-scale/04-hot-keys-and-hot-partitions.md)
