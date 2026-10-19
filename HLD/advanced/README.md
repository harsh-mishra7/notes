# HLD — Advanced

Builds on [basics](../basics/). Basics covers the parts of a system; this folder covers how they agree, fail, and scale together.

## 01 — Consensus & Coordination
Leader election, quorums, Raft / Paxos, distributed locks, gossip & failure detection, logical clocks (Lamport, vector clocks).

## 02 — Distributed Transactions
Two-phase commit, sagas, transactional outbox, change data capture (CDC), exactly-once semantics.

## 03 — Storage Internals
B-trees vs LSM trees, write-ahead logs, bloom filters, columnar storage, time-series & search engines.

## 04 — Event-Driven Architecture
Kafka internals, event sourcing, CQRS, stream processing, backpressure.

## 05 — Microservices Patterns
Service discovery, circuit breakers, bulkheads, service mesh, API versioning, monolith → microservices.

## 06 — Reliability & Observability
SLIs / SLOs / error budgets, logs-metrics-traces, graceful degradation, chaos engineering.

## 07 — Multi-Region & Scale
Geo-replication, active-active vs active-passive, disaster recovery (RPO / RTO), hot keys & hot partitions.

## 08 — Case Studies
End-to-end designs: URL shortener, chat, news feed, notification system, ride matching, video streaming.
