# Problem Statement: Unique ID Generator

## Overview
Design a distributed service that generates unique IDs for use as database primary keys across many services.

## Functional Requirements
- Generate globally unique 64-bit IDs
- IDs are roughly sortable by creation time
- IDs are numeric only
- Multiple clients/services can request IDs concurrently
- Optional: request IDs in batches

## Non-Functional Requirements
- 10,000+ IDs per second per node, up to 1M+ cluster-wide
- Latency < 1 ms per ID
- No single point of failure
- No coordination on the hot path where avoidable
- Tolerate clock skew and node restarts without duplicates
