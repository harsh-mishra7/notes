# Problem Statement: URL Shortener

## Overview
Design a service like bit.ly that turns long URLs into short links and redirects visitors to the original URL.

## Functional Requirements
- Given a long URL, generate a unique short URL
- Visiting a short URL redirects to the original URL
- Users can optionally choose a custom alias
- Links can have an optional expiry time
- Basic click analytics per link (count, timestamp)

## Non-Functional Requirements
- 100M new URLs per month; read:write ratio 100:1
- Redirect latency p99 < 100 ms
- Availability 99.99% for redirects
- Short codes must be unpredictable-enough and never collide
- Links must persist for at least 5 years
- Handle traffic spikes on viral links
