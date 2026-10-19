# Logs, Metrics & Traces

## Brief

**Observability is being able to figure out what's going on inside a running system just by looking at what it emits — and logs, metrics and traces are the three main kinds of data it emits.**

**Metrics** tell you *that* something is wrong (error rate jumped). **Traces** tell you *where* (the payment service call is slow). **Logs** tell you *why* (`card processor returned 503: connection pool exhausted`). You need all three, and you need them linked together.

Monitoring answers questions you thought of in advance ("is CPU high?"). Observability lets you answer questions you didn't expect ("why are only Android users in Brazil seeing slow checkouts?").

---

## The problem it solves: debugging 40 services at 3 AM

A user request touches many services:

```
User ──► API Gateway ──► Order Svc ──► Inventory Svc ──► DB
                             │
                             ├──► Payment Svc ──► Card processor (external)
                             │
                             └──► Notification Svc ──► Kafka
```

The alert says: "checkout p99 latency is 4 seconds". Now what?

- SSH into 40 machines and `grep` log files? ❌ Too slow, and pods have already been replaced.
- Every service's own logs say "request OK" — each one only sees its own piece. ❌
- Which of the 6 hops added the 3.5 seconds? Nobody knows. ❌

With observability:

```
1. Metrics dashboard:  p99 jumped at 02:14, only on /checkout           (WHAT + WHEN)
2. Trace of a slow request: 3.4 s spent in Payment Svc → card processor  (WHERE)
3. Logs filtered by that trace_id: "connection pool exhausted (max=10)"  (WHY)
```

Three clicks, not three hours.

---

## The analogy that makes it click

**A hospital patient.**

- **Metrics** are the vital-signs monitor: heart rate, blood pressure, temperature — numbers sampled over time. Cheap to record, great for spotting "something's off" and setting alarms.
- **Logs** are the nurse's notes: "14:02 — patient complained of chest pain after taking medication X." Detailed, specific events — but you'd never read every note for every patient.
- **Traces** are the patient's journey through the hospital: ER (10 min) → X-ray (45 min waiting!) → doctor (5 min) → pharmacy. They show *where the time went* across departments.

A good doctor uses all three: the monitor beeps (metric), they check the journey (trace), then read the notes (logs).

---

## The vocabulary

| Term | Meaning |
|---|---|
| **Log** | A timestamped record of a single event. |
| **Structured log** | A log written as key-value data (usually JSON) instead of free text. |
| **Metric** | A number measured over time, with labels: `http_requests_total{route="/checkout", code="500"}`. |
| **Label / tag** | A key-value dimension on a metric (`region`, `route`, `status`). |
| **Cardinality** | Number of unique label combinations = number of separate time series. |
| **Trace** | The full path of one request across all services. |
| **Span** | One unit of work inside a trace (one service call, one DB query), with a start time and duration. |
| **Context propagation** | Passing the trace ID from service to service (usually in HTTP headers). |
| **Sampling** | Keeping only some traces/logs to control cost. |

---

## The three pillars side by side

| | **Logs** | **Metrics** | **Traces** |
|---|---|---|---|
| Answers | *Why* did it happen? | *What* is happening, how much? | *Where* did time go? |
| Shape | Text/JSON event | Number + labels + timestamp | Tree of spans |
| Volume / cost | High (every event) | Low (aggregated) | Medium (usually sampled) |
| Great for | Error details, audits, debugging one request | Dashboards, alerts, trends, [SLOs](01-sli-slo-error-budgets.md) | Latency breakdown across services |
| Weak at | Aggregations, cheap long retention | Detail on a single request | Overall trends |
| Typical tools | ELK / OpenSearch, Loki, Splunk | Prometheus, Grafana, Datadog | Jaeger, Zipkin, Tempo |

---

## Logs

### Unstructured vs structured

```
❌ Unstructured:
2026-10-19 02:14:07 ERROR Payment failed for user 42 order 9917 after 3400ms

✅ Structured (JSON):
{"ts":"2026-10-19T02:14:07Z","level":"error","service":"payment",
 "msg":"payment failed","user_id":42,"order_id":9917,
 "duration_ms":3400,"error":"pool exhausted","trace_id":"4bf92f3577b34da6a3ce929d0e0e4736"}
```

With the unstructured line, finding "all payment errors over 3 s for user 42" needs fragile regexes. With JSON, it's a simple query: `service=payment AND level=error AND duration_ms>3000`.

### Logging rules of thumb

- **Always include `trace_id`** — this is what links logs to traces.
- **Use levels properly:** `DEBUG` (off in prod), `INFO` (normal events), `WARN` (odd but handled), `ERROR` (needs attention).
- **Never log secrets or PII** — passwords, tokens, full card numbers.
- **Log to stdout**, let an agent (Fluent Bit, Vector, Filebeat) ship it to a central store. Containers die; local files die with them.
- **Logs are expensive at scale.** Sample noisy `INFO` logs; keep all errors.

---

## Metrics

### The metric types (Prometheus naming)

| Type | What it is | Goes... | Example | You usually query |
|---|---|---|---|---|
| **Counter** | Running total | Only up (resets on restart) | `http_requests_total` | `rate()` — requests per second |
| **Gauge** | Current value | Up and down | `queue_depth`, `memory_bytes` | The raw value |
| **Histogram** | Counts of values in buckets | — | `request_duration_seconds_bucket{le="0.3"}` | `histogram_quantile(0.99, ...)` — p99 |
| **Summary** | Percentiles computed in the client | — | `rpc_duration_seconds{quantile="0.99"}` | The precomputed quantile |

```
Histogram buckets for request latency (cumulative):

  le="0.05"  ███████████████████████████████  6200
  le="0.1"   ██████████████████████████████████████  7800
  le="0.3"   ███████████████████████████████████████████  9500
  le="1.0"   ████████████████████████████████████████████  9900
  le="+Inf"  ████████████████████████████████████████████  10000

  → 95% of requests ≤ 300 ms, 99% ≤ 1 s
```

**Why histograms beat summaries for most uses:** you can add histogram buckets across 50 servers and *then* compute p99. You can't average 50 servers' p99s — that gives a meaningless number.

### What to measure: RED and USE

Two checklists so you don't stare at 500 random graphs.

**RED — for services (request-driven things)**

| Letter | Metric | Example |
|---|---|---|
| **R**ate | Requests per second | 1,200 req/s |
| **E**rrors | Failed requests per second (or %) | 0.3% 5xx |
| **D**uration | Latency distribution | p50 40 ms, p99 280 ms |

**USE — for resources (CPU, disk, memory, connection pools)**

| Letter | Metric | Example |
|---|---|---|
| **U**tilization | % of time the resource is busy | CPU 75% |
| **S**aturation | Extra work waiting that it can't serve yet | Run queue length, threads waiting for a DB connection |
| **E**rrors | Error events | Disk I/O errors, dropped packets |

RED tells you **users are hurting**. USE tells you **which resource is the bottleneck**. Google's SRE book has a similar list, the **four golden signals**: latency, traffic, errors, saturation.

### Cardinality: the metric bill killer

Each unique combination of labels is a **separate time series** stored in memory.

```
http_requests_total{route, method, status}
   20 routes × 4 methods × 10 statuses = 800 series   ✅ fine

http_requests_total{route, method, status, user_id}
   800 × 1,000,000 users = 800,000,000 series          ❌ Prometheus falls over
```

**Rule:** labels must have a small, bounded set of values. Never put `user_id`, `order_id`, email, full URL with IDs, or timestamps in metric labels. That detail belongs in **logs and traces**.

---

## Distributed tracing

### Traces and spans

A **trace** is one request's whole journey. It's a tree of **spans**. Each span has: trace ID, its own span ID, parent span ID, name, start time, duration, and attributes.

```
Trace 4bf92f35...   total 3.6 s
│
├─ [API Gateway]  POST /checkout ─────────────────────────────────── 3.6 s
│   └─ [Order Svc]  create_order ─────────────────────────────────── 3.55 s
│        ├─ [Inventory]  reserve_items ──── 80 ms
│        │    └─ [DB] UPDATE stock ─ 25 ms
│        ├─ [Payment]  charge ────────────────────────────────── 3.4 s   ◄── the culprit
│        │    └─ [HTTP] POST card-processor ──────────────────── 3.38 s
│        └─ [Notification] enqueue ─ 4 ms
```

In a UI like Jaeger, this is shown as a waterfall — the slow bar jumps out immediately.

### Context propagation: how the trace ID travels

Each service must pass the trace context to the next call, or the trace breaks into pieces.

```
API Gateway                       Order Svc                        Payment Svc
 starts trace                      reads header,                    reads header,
 trace_id = 4bf9...                creates child span               creates child span
 span_id  = 00f0...                parent = 00f0...                 parent = b7ad...
      │                                 │                                │
      └── HTTP header ─────────────────►└── HTTP header ────────────────►
          traceparent: 00-4bf92f3577b34da6a3ce929d0e0e4736-00f067aa0ba902b7-01
                       │  │                                │                │
                    version  trace-id (32 hex)       parent span-id     flags (01 = sampled)
```

That `traceparent` header is the **W3C Trace Context** standard. For async hops (Kafka, SQS), the same context goes into **message headers**, so a trace can cross a queue.

### Sampling

Tracing every request at 100k req/s is expensive. So you sample:

| Strategy | How | Pro | Con |
|---|---|---|---|
| **Head-based** | Decide at the start (e.g. keep 1%) and pass the decision downstream | Simple, cheap | Might throw away the one slow/failed trace you needed |
| **Tail-based** | Collect all spans, decide *after* the trace finishes (keep all errors + slow ones + 1% of the rest) | Keeps the interesting traces | Must buffer full traces in a collector; more infra |

---

## Linking the pillars

The real power is jumping between them:

```
 Metric alert ──(exemplar: a trace_id attached to a histogram bucket)──► Trace
      ▲                                                                   │
      │                                                         (trace_id in log fields)
      │                                                                   ▼
 Dashboard ◄──────────────(derive metrics from logs/spans)──────────── Logs
```

The glue is the **trace ID**: in log fields, in trace spans, and as **exemplars** on metrics.

---

## OpenTelemetry: one standard to collect it all

Before, every vendor had its own agent and SDK — switching vendors meant re-instrumenting all your code. **OpenTelemetry (OTel)** is the CNCF standard (a merger of OpenTracing and OpenCensus) for producing telemetry.

```
 ┌─────────────┐   OTLP    ┌──────────────────┐      ┌──► Prometheus / Mimir  (metrics)
 │ Your app +  │ ────────► │  OTel Collector  │ ─────┼──► Jaeger / Tempo      (traces)
 │ OTel SDK    │           │ (batch, sample,  │      ├──► Loki / Elasticsearch (logs)
 └─────────────┘           │  filter, export) │      └──► Datadog / Honeycomb / ... (vendor)
                           └──────────────────┘
```

- **SDKs + auto-instrumentation** for most languages: HTTP servers, DB drivers, gRPC get spans for free.
- **OTLP** — one wire protocol for logs, metrics and traces.
- **Collector** — receives, processes (sampling, dropping PII), and exports to any backend.
- **Win:** instrument once, change backends via config.

---

## Where it's used

| System | How it fits in |
|---|---|
| **Prometheus** | Pull-based metrics: scrapes `/metrics` endpoints every N seconds; PromQL for queries and alert rules. CNCF graduated. |
| **Grafana** | Dashboards over many sources (Prometheus, Loki, Tempo, Elasticsearch...). |
| **Grafana Loki** | Log store that indexes only labels, not full text — cheap. |
| **ELK / OpenSearch** | Elasticsearch (or OpenSearch) + Logstash + Kibana: full-text searchable logs (see [inverted index](../03-storage-internals/05-search-engines-and-inverted-index.md)). |
| **Jaeger** | Tracing backend, originally built at Uber. CNCF graduated. |
| **Zipkin** | Earlier tracing system from Twitter, inspired by Google's **Dapper** paper (2010). |
| **Datadog, New Relic, Honeycomb** | Commercial all-in-one platforms. |
| **Long-term metrics** (Thanos, Mimir, VictoriaMetrics) | Scale Prometheus beyond one server; built on [time-series storage](../03-storage-internals/06-time-series-databases.md). |

---

## Gotchas

- **Alert on symptoms, not causes.** Page on SLO burn rate or user-facing errors, not "CPU 85%". Use cause metrics for diagnosis.
- **Averages lie.** Plot p50/p95/p99, not mean latency (see [percentiles](../../basics/03-core-scalability-concepts/02-latency-vs-throughput.md#percentiles-p50-p95-p99)).
- **Never average percentiles** across hosts. Aggregate histograms, then compute the quantile.
- **High-cardinality labels** silently blow up memory and cost.
- **Broken propagation** — one service that doesn't forward `traceparent` cuts every trace in two. Async hops and thread pools are the usual culprits.
- **Clock skew** makes child spans look like they started before their parent (see [time and clocks](../01-consensus-and-coordination/06-time-and-clocks.md)).
- **Observability costs real money** — often a big line on the infra bill. Set retention (e.g. 15 days of raw logs, 13 months of downsampled metrics) and sample.
- **Logging in hot loops** can itself become the bottleneck. Log asynchronously.
