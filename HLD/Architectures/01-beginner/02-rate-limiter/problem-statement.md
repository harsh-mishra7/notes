# Problem Statement: Rate Limiter

## Overview
Design a rate limiter that restricts how many requests a client can make to an API within a time window.

## Functional Requirements
- Limit requests per client by user ID, IP, or API key
- Support different limits per endpoint and per tier (free/paid)
- Reject excess requests with HTTP 429 and informative headers
- Rules are configurable without redeploying
- Support bursts up to a configured size

## Non-Functional Requirements
- Adds < 5 ms latency per request
- Works across multiple API server instances (distributed)
- Handles 1M requests/second overall
- Highly available; if the limiter fails, define and justify fail-open vs fail-closed
- Limits must be accurate within a small tolerance
