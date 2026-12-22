# Problem Statement: Web Crawler

## Overview
Design a crawler that discovers and downloads web pages at scale for a search engine.

## Functional Requirements
- Start from seed URLs and discover new links
- Download and store page content
- Avoid re-crawling duplicate URLs and duplicate content
- Respect robots.txt and per-site politeness delays
- Re-crawl pages periodically based on how often they change

## Non-Functional Requirements
- Crawl 1 billion pages per month
- Scalable horizontally; extensible to new content types
- Robust against spider traps, malformed HTML, and slow/dead servers
- Politeness: never overload a single host
- Fault tolerant; crawl progress survives machine failures
