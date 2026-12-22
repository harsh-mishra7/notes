# Problem Statement: Typeahead / Autocomplete

## Overview
Design a search autocomplete service that suggests completions as the user types.

## Functional Requirements
- Return top-N (e.g. 5-10) suggestions for a typed prefix
- Suggestions ranked by popularity/frequency
- Suggestions update to reflect new trending queries
- Support filtering of offensive/blocked terms
- Optional: personalization and multi-language

## Non-Functional Requirements
- 10M DAU; peak 100K+ queries/second (one per keystroke)
- Latency p99 < 50-100 ms
- Highly available
- Suggestions may be slightly stale (minutes to hours)
- Index must fit and scale with billions of historical queries
