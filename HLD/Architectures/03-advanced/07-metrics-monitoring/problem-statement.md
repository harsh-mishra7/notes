# Problem Statement: Metrics Monitoring & Alerting

## Overview
Design a system that collects, stores, queries, and alerts on metrics from thousands of servers, like Prometheus/Datadog.

## Functional Requirements
- Collect metrics (CPU, memory, request counts, etc.) from many hosts and services
- Store time-series data
- Query and aggregate over time ranges for dashboards
- Define alert rules and notify via email/Slack/pager
- Support retention policies and downsampling

## Non-Functional Requirements
- 100M metric data points per second at peak; 10K servers each with hundreds of metrics
- Dashboard query latency < 1 second for common queries
- Ingest must not lose data under bursts
- High availability, especially for the alerting path
- Alerts fire within about a minute of a condition
- Control storage cost for long retention
