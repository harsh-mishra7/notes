# Metrics & Monitoring System (Datadog / Prometheus) — Prerequisites

Study these before attempting the design. **Must know** first, then **Good to know**.

---

## Must know

| Topic | Why you need it here |
|---|---|
| [Time-series databases](../../../advanced/03-storage-internals/06-time-series-databases.md) | The core storage for metrics |
| [Logs, metrics & traces](../../../advanced/06-reliability-and-observability/02-logs-metrics-traces.md) | What logs, metrics, and traces are |
| [Kafka internals](../../../advanced/04-event-driven-architecture/01-kafka-internals.md) | Ingesting millions of data points per second |
| [Stream processing](../../../advanced/04-event-driven-architecture/04-stream-processing.md) | Real-time aggregation and alerting |
| [Row vs columnar storage](../../../advanced/03-storage-internals/04-row-vs-columnar-storage.md) | Compressing and querying metric data |
| [Sharding & partitioning](../../../basics/04-databases/05-sharding-and-partitioning.md) | Partitioning by metric / time |
| [SLIs, SLOs & error budgets](../../../advanced/06-reliability-and-observability/01-sli-slo-error-budgets.md) | Alerts are built on SLOs |

## Good to know

| Topic | Why you need it here |
|---|---|
| [B-trees vs LSM trees](../../../advanced/03-storage-internals/01-b-trees-vs-lsm-trees.md) | Write-optimized storage underneath |
| [Hot keys & hot partitions](../../../advanced/07-multi-region-and-scale/04-hot-keys-and-hot-partitions.md) | High-cardinality metrics |
| [Backpressure](../../../advanced/04-event-driven-architecture/05-backpressure.md) | Agents flooding the ingestion pipeline |
| [Graceful degradation & load shedding](../../../advanced/06-reliability-and-observability/03-graceful-degradation-and-load-shedding.md) | Monitoring must survive the outage it's reporting |
| [Disaster recovery (RPO / RTO)](../../../advanced/07-multi-region-and-scale/03-disaster-recovery-rpo-rto.md) | Retention and recovery |
| [Geo-replication](../../../advanced/07-multi-region-and-scale/01-geo-replication.md) | Collecting from many regions |
