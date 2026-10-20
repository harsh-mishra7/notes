# Metrics & Monitoring System (Datadog / Prometheus) — Architecture

## Brief

**A metrics monitoring system collects numeric measurements (CPU, request rate, error count, latency) from thousands of machines every few seconds, stores them as time series, lets people graph and query them, and pages someone when a number crosses a line.**

It's a firehose of tiny writes, an analytics engine for reads, and an alarm system that must keep working during the very outage it is reporting.

---

## The analogy that makes it click

**A hospital's patient monitoring ward.**

- Every bed has sensors that report heart rate, blood pressure and oxygen every few seconds. → **agents emitting metrics**
- All readings stream to the **nurses' station**, where they're written into each patient's chart. → **ingestion + time-series storage**
- Doctors look at charts: "show me this patient's heart rate over the last 6 hours". → **dashboards and queries**
- Old charts are summarized ("average BP per day last month") and the second-by-second detail is thrown away. → **downsampling and retention**
- If oxygen drops below 90% **for more than a minute**, an alarm rings and the on-call nurse is paged — but only once, not 50 times. → **alerting, with grouping and dedup**
- The alarm system has its own power supply. If the ward loses power, the alarms still work. → **monitoring must survive the outage**

---

## Requirements

### Functional

| # | Requirement |
|---|---|
| F1 | **Ingest** metrics from agents/services: counters, gauges, histograms, with labels (`host`, `service`, `region`) |
| F2 | **Query** a series or aggregate over time ranges: `avg(cpu) by (service) over last 1h, 1-min steps` |
| F3 | **Dashboards** that refresh periodically |
| F4 | **Alert rules** ("p99 latency > 500 ms for 5 min") with notifications to PagerDuty / Slack / email |
| F5 | **Retention + downsampling**: raw data for days, coarser data for months/years |
| F6 | **Multi-tenant** (Datadog-style SaaS): each customer's data isolated and limited |

Out of scope: logs and traces (see [Logs, metrics & traces](../../../advanced/06-reliability-and-observability/02-logs-metrics-traces.md) for how they differ).

### Non-functional

| Requirement | Target / reasoning |
|---|---|
| **Write throughput** | Millions of samples/sec, sustained, 24/7 |
| **Ingest availability > perfect consistency** | Better to accept data and show it a few seconds late than to reject it |
| **Freshness** | Data queryable within ~10–30 s of being emitted |
| **Alert latency** | Fire within ~1 minute of the condition being true |
| **Query latency** | Dashboards < 1–2 s for recent data; longer ranges can be slower |
| **Storage efficiency** | ~1–2 bytes/sample after compression |
| **Reliability** | Monitoring must stay up when the systems it watches are down |

The workload is extremely **write-heavy** (every sample is written; only a fraction is ever read), and reads are mostly about **recent** data.

---

## Back-of-the-envelope estimation

These are **estimates** for a mid-size SaaS provider; real numbers vary widely.

**Assumptions**

- 50,000 monitored hosts across all tenants
- 500 active series per host (system metrics + app metrics + containers)
- Collection interval: 10 s
- Compressed storage: ~1.5 bytes/sample (Gorilla-style compression, see [Time-series databases](../../../advanced/03-storage-internals/06-time-series-databases.md))

**Write QPS**

```
Active series     = 50,000 hosts × 500        = 25,000,000 series
Samples/sec       = 25M / 10 s                = 2,500,000 samples/s
Peak (×2)                                     ≈ 5,000,000 samples/s
Write requests    = 50,000 agents / 10 s      = 5,000 requests/s (each a batch of ~500 samples)
```

**Storage**

```
Samples/day       = 2.5M × 86,400             ≈ 216 billion/day
Raw (compressed)  = 216B × 1.5 B              ≈ 324 GB/day
Raw, 15 days                                  ≈ 4.9 TB

5-min rollups (min, max, sum, count = 4 values per 5 min vs 30 raw samples)
                  ≈ 4/30 of raw               ≈ 43 GB/day
5-min, 13 months  ≈ 43 GB × 395               ≈ 17 TB

1-hour rollups    ≈ 4/360 of raw              ≈ 3.6 GB/day → 3 years ≈ 4 TB
```

Total ~26 TB of durable data — fine for **object storage** (S3/GCS), which handles replication itself.

**Memory for the index**

```
Each active series needs its labels + index entry + an open in-memory chunk in RAM.
Assume ~2 KB/series (estimate)  → 25M × 2 KB ≈ 50 GB across ingesters
× replication factor 3          ≈ 150 GB RAM  → e.g. 15–20 ingester nodes
```

Memory per series is why **cardinality** (number of unique series) is the number that actually breaks these systems.

**Bandwidth**

```
On the wire: batched + compressed protobuf ≈ ~20 B/sample (estimate)
2.5M × 20 B ≈ 50 MB/s ingress  (×3 if replicated through Kafka ≈ 150 MB/s disk writes)
```

**Reads**

```
Dashboards: 20,000 open dashboards × 15 panels / 60 s refresh ≈ 5,000 queries/s
Alert rules: 500,000 rules evaluated every 60 s              ≈ 8,300 queries/s
```

Alert evaluation alone is a bigger query load than humans. Reads are far fewer than writes in *samples*, but each read may scan millions of samples.

---

## API design

### Ingestion (push from agent)

```http
POST /api/v1/series
Content-Type: application/x-protobuf
Content-Encoding: snappy
Authorization: ApiKey <tenant key>

(decoded body)
{
  "series": [
    { "metric": "http_requests_total",
      "labels": { "service": "checkout", "host": "web-17", "status": "500" },
      "type": "counter",
      "points": [[1792400000, 18234], [1792400010, 18240]] },
    { "metric": "cpu_usage_percent",
      "labels": { "host": "web-17", "core": "0" },
      "type": "gauge",
      "points": [[1792400000, 63.2]] }
  ]
}
→ 202 Accepted
→ 429 Too Many Requests  (tenant over sample-rate or series limit; Retry-After set)
```

For pull mode, each service instead exposes `GET /metrics` in a plain text format and the collector scrapes it.

### Query

```http
GET /api/v1/query_range?query=sum(rate(http_requests_total{status=~"5.."}[5m])) by (service)
                       &start=1792396400&end=1792400000&step=60
```

```json
{ "status": "success",
  "data": { "resultType": "matrix",
    "result": [
      { "metric": { "service": "checkout" },
        "values": [[1792396400, "2.1"], [1792396460, "2.4"]] } ] } }
```

### Alert rules

```http
POST /api/v1/alert-rules
{ "name": "CheckoutHighErrorRate",
  "expr": "sum(rate(http_requests_total{service=\"checkout\",status=~\"5..\"}[5m])) / sum(rate(http_requests_total{service=\"checkout\"}[5m])) > 0.02",
  "for": "5m",
  "labels": { "severity": "page", "team": "payments" },
  "notify": ["pagerduty:payments-oncall", "slack:#payments-alerts"] }

POST /api/v1/silences  { "matchers": {"service": "checkout"}, "ends_at": "...", "comment": "deploy" }
```

---

## Data model

### A series and its identity

```
series key   = metric name + sorted labels
               http_requests_total{host="web-17",service="checkout",status="500"}
series_id    = hash(tenant_id, series key)        ← 64-bit ID used everywhere internally
sample       = (series_id, timestamp_ms, float64 value)
```

### Inverted index (to find series by label)

```
label pair               → postings list (sorted series_ids)
service="checkout"       → [12, 57, 903, 1204, ...]
status="500"             → [57, 1204, 5531, ...]
query {service="checkout", status="500"}  = intersect lists → [57, 1204]
```

Same idea as a search engine index: it answers "which series match these labels" without scanning all series.

### On-disk layout (Prometheus/Cortex/Mimir-style blocks)

```
tenant-42/
  01HZX...(block: 2h of data)/
     meta.json        ← time range, series count, compaction level, resolution
     index            ← label → postings, series → chunk refs
     chunks/000001    ← Gorilla-compressed chunks, ~120 samples each
     tombstones       ← deletions
  01HZY.../           ← next 2h block
  ...
  compacted blocks: 2h → 12h → 24h (fewer, bigger files)
  downsampled blocks: resolution=5m, resolution=1h
```

Data is **partitioned by time** (each block covers a fixed window), and a block is immutable once written. Retention = delete whole blocks. Compression and time partitioning are covered in [Time-series databases](../../../advanced/03-storage-internals/06-time-series-databases.md); the columnar idea (store all timestamps together, all values together) is from [Row vs columnar storage](../../../advanced/03-storage-internals/04-row-vs-columnar-storage.md).

### Which store and why

| Data | Store | Why |
|---|---|---|
| Incoming samples (buffer) | **Kafka** | Absorbs bursts, decouples agents from storage, replayable ([Kafka internals](../../../advanced/04-event-driven-architecture/01-kafka-internals.md)) |
| Recent data (last ~2 h) | **Ingester memory + WAL** | Fast writes, fast queries for "now"; WAL recovers memory after crash |
| Historical blocks | **Object storage (S3/GCS)** | Cheap, durable, effectively unlimited; immutable blocks fit perfectly |
| Block index cache, query results | **Memcached/Redis** | Avoid re-reading S3 and re-computing dashboards |
| Dashboards, alert rules, silences, tenants, API keys | **Relational DB** (Postgres) | Small, relational, needs transactions |
| Active alert state | Ruler memory + persisted to a small store | Survive restarts without re-firing everything |

---

## High-level architecture

```
  ┌──────────────┐ ┌──────────────┐ ┌──────────────┐
  │ Host agent   │ │ App w/ SDK   │ │ K8s collector│   (pull/scrape locally, push batches)
  └──────┬───────┘ └──────┬───────┘ └──────┬───────┘
         └────────────────┼────────────────┘
                          ▼
              ┌───────────────────────┐
              │ Load balancer         │
              └───────────┬───────────┘
              ┌───────────▼───────────┐       ┌───────────────────┐
              │ Ingestion gateway     │──────►│ Limits / tenant   │
              │ auth, validate, rate &│       │ config (Postgres) │
              │ cardinality limits    │       └───────────────────┘
              └───────────┬───────────┘
                          │ partition by hash(tenant, series_id)
              ┌───────────▼───────────┐
              │ Kafka  (metrics topic)│──────────────────────┐
              └───────────┬───────────┘                      │
                          │                                  ▼
              ┌───────────▼───────────┐        ┌───────────────────────┐
              │ Ingesters (sharded)   │        │ Stream aggregator     │
              │ in-memory head + WAL  │        │ (optional pre-agg /   │
              └───────────┬───────────┘        │  streaming alerts)    │
                          │ flush 2h blocks    └───────────────────────┘
              ┌───────────▼───────────┐       ┌───────────────────────┐
              │ Object storage (S3)   │◄─────►│ Compactor/Downsampler │
              │ immutable blocks      │       │ merge, rollup, delete │
              └───────────▲───────────┘       └───────────────────────┘
                          │
              ┌───────────┴───────────┐
              │ Store gateways        │  (serve old blocks, index cache)
              └───────────▲───────────┘
                          │
  ┌──────────┐  ┌─────────┴────────────┐   recent   ┌────────────┐
  │ Dashboard├─►│ Query frontend       │──data────► │ Ingesters  │
  │ UI / API │  │ split, cache, queue  │            └────────────┘
  └──────────┘  └─────────▲────────────┘
                          │ periodic queries
              ┌───────────┴───────────┐       ┌───────────────────────┐
              │ Ruler (alert rule     │──────►│ Alertmanager (HA)     │
              │ evaluation)           │ alerts│ dedup, group, silence,│
              └───────────────────────┘       │ route, inhibit        │
                                              └──────────┬────────────┘
                                                         ▼
                                          PagerDuty / Slack / Email / Webhook
```

### Flow 1: Write path

1. The agent on each host collects metrics (often by scraping local endpoints), batches ~10 s of samples, compresses, and pushes.
2. Ingestion gateway authenticates the tenant, validates names/labels, and enforces **per-tenant limits** (samples/s, active series). Over the limit → `429`.
3. Gateway writes the batch to **Kafka**, partitioned by `hash(tenant, series_id)` so every sample of a series lands in the same partition, in order. Acks the agent once Kafka has it (`acks=all`).
4. Each ingester consumes its partitions, appends samples to the series' open in-memory chunk, and writes a **WAL** entry ([Write-ahead log](../../../advanced/03-storage-internals/02-write-ahead-log.md)).
5. Every 2 hours the ingester **cuts a block** (compressed chunks + index), uploads it to object storage, and truncates its WAL. Kafka offsets are committed after the upload.

### Flow 2: Query path

1. Dashboard sends a PromQL-style query to the **query frontend**.
2. Frontend **splits** long ranges into per-day pieces, checks the **results cache** for each piece, and only computes missing ones.
3. Queriers fan out: last ~2 h → **ingesters** (in memory); older → **store gateways** reading blocks from S3 (choosing raw/5m/1h resolution based on the range and step).
4. Queriers use the inverted index to find matching series, decompress the relevant chunks, run the functions (`rate`, `sum by`), merge results, and dedupe overlapping data from replicas.
5. Result goes back to the frontend, gets cached, and returns to the UI.

### Flow 3: Alerting

1. The **ruler** loads each tenant's rules and evaluates each one every 30–60 s by issuing a query (same query path).
2. Condition true → alert is `PENDING`; still true after `for: 5m` → `FIRING`, sent to **Alertmanager**. (The `for` clause stops a single noisy spike from paging anyone.)
3. Alertmanager **dedupes** (the same alert from HA ruler replicas), **groups** (50 hosts failing → one notification "50 hosts down in checkout"), applies **silences** and **inhibition** (if the whole region is down, suppress per-host alerts), and **routes** by labels to the right team's channel.
4. Condition clears → `RESOLVED` notification.

### Flow 4: Compaction, downsampling, retention

1. Compactor merges small 2h blocks into bigger ones (fewer files → faster queries) and dedupes replica copies.
2. It produces **downsampled** blocks (5-min and 1-hour) storing min/max/sum/count per window.
3. It deletes blocks older than each resolution's retention by deleting whole objects.

---

## Deep dives

### 1. Push vs pull collection

| | **Pull (Prometheus scrapes `/metrics`)** | **Push (agent sends to backend — Datadog, OTLP)** |
|---|---|---|
| Who initiates | Monitoring server | The monitored host |
| Liveness for free | ✅ Failed scrape = target is down (`up == 0`) | ❌ Silence is ambiguous — need heartbeats |
| Control of load | ✅ Server sets the pace | ❌ Clients can flood you (needs limits/[backpressure](../../../advanced/04-event-driven-architecture/05-backpressure.md)) |
| Short-lived jobs (batch, serverless) | ❌ May die before being scraped | ✅ Push before exit |
| Across firewalls / NAT / SaaS | ❌ Server must reach every target | ✅ Outbound HTTPS only |
| Service discovery | Server must know all targets | Targets just need the endpoint |

**Recommendation:** for a multi-tenant SaaS, **push to the backend**, but run a local agent that **pulls** from processes on its own host. You get pull's simplicity locally and push's firewall-friendliness globally. Add an agent heartbeat metric so "no data" can alert.

### 2. Sharding the write path

Where do 2.5M samples/s go? We need to partition by something ([Sharding & partitioning](../../../basics/04-databases/05-sharding-and-partitioning.md)).

| Shard by | Writes | Queries | Problem |
|---|---|---|---|
| **Time** (all writes go to "current" shard) | ❌ Every write hits one shard | Range queries touch few shards | Hot shard — the classic time-series trap |
| **Metric name** | OK | One metric = one shard ✅ | Popular metrics (`cpu_usage`) become huge hot shards |
| **Tenant** | OK for small tenants | Simple isolation | A giant tenant overflows one shard |
| **Series ID hash** (tenant + metric + labels) | ✅ Even spread | ❌ Every query fans out to all shards | Fan-out cost; mitigated by "shuffle sharding" a tenant onto a subset of N shards |

**Recommendation:** **hash by series** across ingesters (even writes), with each tenant limited to a subset of shards (shuffle sharding, so one bad tenant can't hurt everyone), and **time-partitioned blocks** inside each shard. Accept query fan-out and fix it with caching and parallelism.

**Why Kafka in front of the ingesters?**

| | Agents → ingesters directly (replicate ×3 in ingesters) | Agents → Kafka → ingesters |
|---|---|---|
| Burst absorption | Ingesters must handle the spike | ✅ Kafka buffers; ingesters catch up |
| Ingester crash | Rebuild from replicas/WAL | ✅ Replay from Kafka offset |
| Extra consumers (streaming alerts, billing, usage) | Hard | ✅ Just add a consumer group |
| Latency / ops | ✅ Lower, fewer moving parts | Extra hop, another cluster to run |

Both are used in the industry (Cortex/Mimir historically replicated in ingesters; newer designs add a Kafka-style log). For an interview, Kafka in front is easy to justify: it turns ingestion into a durable buffer.

### 3. High cardinality

Every unique label combination is a new series. A developer adds `user_id` as a label and 25M series become 2 billion. Memory runs out, the index explodes, queries time out. This is the most common way real monitoring systems fall over ([Hot keys & hot partitions](../../../advanced/07-multi-region-and-scale/04-hot-keys-and-hot-partitions.md) is the related skew problem).

| Defence | How |
|---|---|
| **Per-tenant series limits** | Gateway tracks active series per tenant (approx with HyperLogLog or per-ingester counts); reject new series above the limit |
| **Per-metric limits** | Cap series per metric name (e.g. 100k) |
| **Label allow/deny lists** | Drop or rewrite labels like `user_id`, `request_id`, raw URLs at the agent or gateway |
| **Cardinality explorer** | Show tenants which metrics/labels are blowing up, so they can fix it |
| **Pre-aggregation** | Agent or stream aggregator sums away a label before storage (`sum without (pod)`) |
| **Use the right tool** | Per-user/per-request detail belongs in logs or traces, not metrics |

**Recommendation:** enforce limits at ingestion (fail fast with a clear error) and give visibility. Never let one tenant's cardinality explosion take down shared ingesters.

### 4. Making queries fast

A query like "error rate across 5,000 pods for the last 30 days" could touch billions of samples.

| Technique | What it does |
|---|---|
| **Pick resolution by range** | Last 6 h → raw; last 30 d → 5-min rollups; last year → 1-hour rollups. A 30-day graph needs ~1,000 points per line, not 260,000. |
| **Query splitting** | Split a 30-day query into 30 one-day queries, run in parallel across queriers |
| **Results cache** | Align `start/end` to the step so repeated dashboard refreshes hit the cache; only the newest slice is recomputed |
| **Recording rules** | Precompute expensive expressions every minute into a new, small series (`job:http_errors:rate5m`); dashboards and alerts read that |
| **Index/chunk caches** | Cache block indexes and hot chunks from S3 in Memcached |
| **Query limits** | Max series per query, max samples, timeouts — protect the cluster from one bad query |

**Recommendation:** downsampling + results cache + recording rules cover most of the load. Rollups must store **min, max, sum, count** (not just average), so you can still compute correct averages and see spikes in old data. Percentiles can't be averaged — keep histogram buckets in rollups instead.

### 5. Reliable, non-noisy alerting

| Option | How | Pros | Cons |
|---|---|---|---|
| **Query-based rule evaluation** (Prometheus ruler) | Run each rule as a query every N seconds | Same language as dashboards; easy to reason about | Adds query load; latency = interval + query time |
| **Streaming evaluation** ([Stream processing](../../../advanced/04-event-driven-architecture/04-stream-processing.md)) | Evaluate conditions on the Kafka stream with windows | Lowest latency; no storage reads | Hard for complex expressions and late data; more state to manage |

**Recommendation:** query-based evaluation for almost everything; streaming only for a few ultra-low-latency rules.

Making alerts trustworthy:

- **`for` durations** and **hysteresis** stop flapping on brief spikes.
- **Alert on symptoms, built on SLOs**: page on fast error-budget burn rate, not on "CPU > 80%" ([SLIs, SLOs & error budgets](../../../advanced/06-reliability-and-observability/01-sli-slo-error-budgets.md)).
- **Grouping + inhibition** in Alertmanager turn 500 per-host alerts into one page.
- **HA rulers** run in pairs; Alertmanager instances gossip and dedupe so you get one notification, not two.
- **Missing data is a signal**: `absent()` rules and agent heartbeats catch "the host stopped reporting."
- **Who watches the watchmen?** Run a **dead man's switch**: an always-firing alert sent to an external service; if it *stops* arriving, the monitoring system itself is broken. Ideally run **meta-monitoring** in a separate cluster/region.

---

## Scaling, bottlenecks & failures

| What breaks first | Symptom | Handling |
|---|---|---|
| **Cardinality explosion** | Ingester OOM, index bloat | Series limits per tenant/metric, label rules, shuffle sharding |
| **Ingestion bursts** (deploy restarts 10k pods, agents retry together) | Gateway overload | Kafka buffer; `429` + `Retry-After`; agents back off with jitter and keep a local disk buffer ([Backpressure](../../../advanced/04-event-driven-architecture/05-backpressure.md)) |
| **Ingester crash** | Lost in-memory head | Replay WAL / Kafka from last committed offset; replicas serve queries meanwhile |
| **Expensive queries** | Queriers saturated, dashboards slow | Query limits, per-tenant query queues/fairness, splitting, cache |
| **Object storage latency** | Slow long-range queries | Store-gateway index cache; prefetch; compaction to fewer, larger blocks |
| **Late/out-of-order samples** | Rejected writes | Accept a small out-of-order window in the head block; agents send in order per series |
| **Kafka lag** | Data appears late; alerts delayed | Alert on consumer lag; scale ingesters; shed low-priority tenants first |

**Monitoring must survive the outage it reports** ([Graceful degradation & load shedding](../../../advanced/06-reliability-and-observability/03-graceful-degradation-and-load-shedding.md)):

- Shed in priority order: drop debug/low-priority metrics → slow dashboards → **never** stop alert evaluation.
- Keep the alerting path (ruler + Alertmanager + notification) as independent as possible from the components it monitors — different cluster, different failure domain.
- Prefer **availability** for ingestion: accept writes even if replicas are degraded; gaps are worse than slight duplication.

**Multi-region** ([Geo-replication](../../../advanced/07-multi-region-and-scale/01-geo-replication.md)): ingest and store **in the region where data originates** (lower latency, data residency, and a region outage only affects that region's data). A global query layer fans out to regional clusters for cross-region dashboards. Object storage replication covers [disaster recovery](../../../advanced/07-multi-region-and-scale/03-disaster-recovery-rpo-rto.md) for historical blocks; the last ~2 h in ingesters/Kafka is the RPO risk.

---

## Trade-offs summary

| Decision | Chosen | Gave up |
|---|---|---|
| Collection | Push from host agents (agent pulls locally) | Pull's built-in "target down" signal (replaced by heartbeats) |
| Ingest buffer | Kafka in front of storage | Extra latency and another system to operate |
| Sharding | Hash by series + shuffle sharding per tenant | Queries must fan out and merge |
| Storage | Memory head + WAL, immutable blocks in object storage | Recent and historical data live in different places → more complex queries |
| Retention | Raw 15 d, 5-min 13 mo, 1-h 3 y | Fine detail on old incidents |
| Rollups | min/max/sum/count per window | Storage vs only keeping averages (avg-only is smaller but lies about spikes) |
| Consistency | Ingest availability over strict consistency | Occasional duplicates (deduped at query time), small gaps |
| Alerting | Query-based rules + Alertmanager | Sub-second alert latency of streaming evaluation |
| Cardinality | Hard limits per tenant | Some customer data is rejected |

---

## Interview checklist

- Clarify scale: hosts, series per host, interval → compute samples/s and **active series** (cardinality).
- Data model: series = metric + labels; samples = (ts, value); inverted index on labels.
- Push vs pull — pick one and justify; mention heartbeats/`up` for liveness.
- Write path: gateway (auth + limits) → Kafka → ingesters (memory + WAL) → 2h blocks → object storage.
- Shard by series hash, not by time; explain the hot-time-shard trap.
- Compression (~1–2 B/sample) and time-partitioned blocks; retention = delete blocks.
- Downsampling with min/max/sum/count; choose resolution based on query range.
- Query path: frontend splitting + results cache, fan-out to ingesters (recent) and store (old), recording rules.
- **High cardinality** is the #1 failure mode — limits, label rules, visibility.
- Alerting: rule evaluation, `for` duration, Alertmanager dedup/grouping/silencing/routing, SLO burn-rate alerts.
- Meta-monitoring and dead man's switch: who monitors the monitor?
- Prefer ingest availability; shed dashboards before alerts.
