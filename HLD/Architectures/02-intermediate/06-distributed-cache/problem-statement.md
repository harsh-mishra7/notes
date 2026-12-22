# Problem Statement: Distributed Cache

## Overview
Design an in-memory distributed cache like Redis/Memcached used by many applications.

## Functional Requirements
- get(key), set(key, value, ttl), delete(key) API
- Configurable TTL and eviction policy (e.g. LRU)
- Data is partitioned across many nodes
- Cache scales out/in without full data loss
- Optional: replication for fault tolerance

## Non-Functional Requirements
- 1M+ operations/second cluster-wide
- Latency < 1 ms for reads
- Highly available; node failure must not take down the cache
- Memory-efficient
- Tunable consistency vs. availability trade-off; define behavior on node failure
