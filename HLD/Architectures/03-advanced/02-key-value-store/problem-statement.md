# Problem Statement: Key-Value Store

## Overview
Design a distributed, persistent key-value store like DynamoDB/Cassandra.

## Functional Requirements
- put(key, value) and get(key) API
- Delete and optional TTL
- Data is persisted durably
- Scales horizontally across many nodes
- Optional: range scans and versioning

## Non-Functional Requirements
- Billions of keys; petabytes of data
- Single-digit millisecond latency at p99
- Highly available; tolerate node and datacenter failures
- Tunable consistency (eventual to strong)
- Automatic partitioning, rebalancing, and recovery
- Define behavior under network partitions
