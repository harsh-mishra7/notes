# Search Engines and the Inverted Index

## Brief

**A search engine turns text into terms, stores a map from each term to the documents containing it (an inverted index), and ranks matching documents by relevance.**

A normal database index answers "find rows where `email = x`." A search engine answers "find the 10 *most relevant* products for `wireless noise cancelling headphones`" — with typos, plurals, synonyms, and ranking. That needs a different pipeline: analyze text at write time, look up terms at query time, score with a formula like BM25.

The data-structure basics (what an inverted index is, trigrams) are covered in [Inverted & Trigram Index](../../../Development/04-search-and-indexing/01-inverted-and-trigram-index.md). This note is about the **system architecture**: analyzers, segments, shards, near-real-time refresh, relevance, and keeping search in sync with your primary database.

---

## The problem: `LIKE '%term%'` doesn't scale or rank

```sql
SELECT * FROM products WHERE description LIKE '%headphone%';
```

| Problem | Why |
|---|---|
| Slow | Leading `%` means a B-tree can't help → full table scan over 50M rows. See [Indexing](../../basics/04-databases/02-indexing.md). |
| Misses matches | "Headphones", "HEADPHONE", "head-phone" don't match exactly. |
| No ranking | A product that mentions "headphone" once in fine print ranks the same as one titled "Headphones". |
| No multi-word logic | "wireless headphones" should prefer docs with *both* words. |

A search engine fixes all four.

---

## The analogy that makes it click

**The index at the back of a textbook — built by a very picky librarian.**

- The librarian reads every page and writes each important word in the back index with page numbers (**inverted index**).
- They ignore "the", "and", "of" (**stop words**), and file "running", "ran", "runs" under "run" (**stemming**).
- When you look up two words, pages that mention both, often, in a short chapter, are probably the best ones (**relevance scoring**).
- New pages get indexed in small batches at the end of each day rather than rewriting the whole index (**segments + refresh**).

---

## The vocabulary

| Term | Meaning |
|---|---|
| **Document** | One searchable item (a JSON object: product, tweet, log line). |
| **Field** | A named part of a document (`title`, `body`, `price`). |
| **Term / token** | A normalized word produced by analysis (`Running` → `run`). |
| **Analyzer** | Pipeline that converts text into terms: char filters → tokenizer → token filters. |
| **Posting list** | For one term: list of doc IDs (plus frequencies, positions) containing it. |
| **Segment** | An immutable mini inverted index on disk. A Lucene index = many segments. |
| **Shard** | One Lucene index; an Elasticsearch index is split into N shards across nodes. |
| **Refresh** | Making recently written docs searchable by opening a new segment. |
| **BM25** | The default relevance scoring function in Lucene / Elasticsearch / OpenSearch. |

---

## Step 1: Analysis (tokenization and analyzers)

The **same analyzer** must run on documents at index time and on the query at search time, or terms won't match.

```
"The Runners' NEW Wireless Head-phones!!"
   │
   ▼  char filters        (strip HTML, map characters)
"The Runners' NEW Wireless Head-phones!!"
   │
   ▼  tokenizer           (split into tokens)
[The] [Runners] [NEW] [Wireless] [Head] [phones]
   │
   ▼  token filters
   │    lowercase       → the runners new wireless head phones
   │    stop words      → runners new wireless head phones
   │    stemming        → runner new wireless head phone
   │    synonyms        → + "headset"
   ▼
terms: runner, new, wireless, head, phone, headset
```

| Filter | Gives you | Risk |
|---|---|---|
| Lowercase | Case-insensitive match | — |
| Stemming | "running" matches "run" | Over-stemming ("universe" vs "university") |
| Stop words | Smaller index | "To be or not to be" becomes empty |
| Synonyms | "tv" matches "television" | Must be maintained; can add noise |
| N-grams / edge n-grams | Autocomplete, partial match | Much bigger index |

Fields like `status`, `sku`, `email` use a **keyword** type — not analyzed, exact match only.

---

## Step 2: The inverted index, built from segments

```
 posting lists (term → doc IDs, term frequency, positions)

 headphone → [ (3, tf=2), (17, tf=1), (42, tf=5) ]
 wireless  → [ (3, tf=1), (42, tf=1), (88, tf=1) ]
 noise     → [ (17, tf=1), (42, tf=2) ]

 query: wireless AND headphone → intersect sorted lists → [3, 42]
```

Posting lists are **sorted by doc ID** so intersection is a fast merge, and they compress well with delta + bit-packing (same tricks as [columnar storage](04-row-vs-columnar-storage.md)). **Positions** enable phrase queries (`"noise cancelling"` = adjacent positions).

### Segments are immutable — just like LSM trees

Lucene never edits an index file in place. It works like an [LSM tree](01-b-trees-vs-lsm-trees.md):

```
 new docs ──► in-memory buffer ──refresh──► new small segment (searchable)
                                                │
 segments: [s1 big][s2 med][s3 small][s4 small] │
                    └──── background merge ─────┘ ──► [s5 bigger]
```

- **Delete** = mark doc as deleted in a bitmap; space is reclaimed at merge.
- **Update** = delete old doc + index new version. So update-heavy workloads are expensive.
- A query searches **every segment** in the shard and merges the results.

---

## Step 3: Near-real-time (NRT) refresh and durability

```
 index request
     │
     ├──► in-memory buffer ──(refresh, default every 1 s)──► new segment in OS cache → SEARCHABLE
     │
     └──► translog (append + fsync per request by default) ──► DURABLE
                                   │
                         (flush) Lucene commit: fsync segments, trim translog
```

- **Refresh** (cheap, ~1 s): makes docs *visible*. Not yet fsynced to disk.
- **Translog**: Elasticsearch's [write-ahead log](02-write-ahead-log.md). If a node crashes, un-flushed docs are replayed from it.
- **Flush**: a Lucene commit that fsyncs segments so the translog can be truncated.

So search is **near**-real-time: a doc you just indexed may not show up for up to the refresh interval. For heavy bulk loads, raise `refresh_interval` (or disable it, then refresh at the end) to build fewer, bigger segments.

---

## Step 4: Relevance with BM25

BM25 scores a doc for each query term, then sums:

```
score(D, Q) = Σ over terms t in Q of
              IDF(t) × [ tf × (k1 + 1) ] / [ tf + k1 × (1 − b + b × |D| / avgdl) ]

 tf     = how often t appears in D
 IDF(t) = rarity of t across all docs (rare terms count more)
 |D|    = length of D,  avgdl = average doc length
 k1 ≈ 1.2 (tf saturation),  b = 0.75 (length normalization)
```

Plain-English intuition:

| Factor | Effect |
|---|---|
| **Term frequency** | More mentions = more relevant, but **saturates** — 50 mentions isn't 50× better than 1 (stops keyword stuffing). |
| **Inverse document frequency** | "headphone" in 0.1% of docs matters more than "new" in 40% of docs. |
| **Length normalization** | A match in a 10-word title beats a match in a 5,000-word manual. |

Real systems layer more on top: **field boosts** (title × 3), freshness, popularity, personalization, and increasingly **learning-to-rank** or **vector (semantic) search** combined with BM25 ("hybrid search").

---

## Step 5: Distribution — shards and replicas

```
 Index "products" : 3 primary shards, 1 replica each

   Node A            Node B            Node C
  ┌──────────┐     ┌──────────┐     ┌──────────┐
  │ P0       │     │ P1       │     │ P2       │
  │ R1       │     │ R2       │     │ R0       │
  └──────────┘     └──────────┘     └──────────┘

 doc routing: shard = hash(_routing or _id) % number_of_primary_shards
```

**Query execution (scatter-gather, "query then fetch"):**

```
 client ──► coordinating node
               │ 1. QUERY phase: send query to one copy (P or R) of every shard
               ▼
        shard 0, 1, 2 each return top-10 (doc IDs + scores)
               │ 2. merge → global top-10
               │ 3. FETCH phase: get full docs for those 10 IDs
               ▼
            response
```

| | Primary shards | Replicas |
|---|---|---|
| Purpose | Split data → scale index size and write throughput | Copies → failover + scale **read** throughput |
| Changeable later? | ❌ Fixed at creation (needs split/shrink or reindex) | ✅ Any time |

Note the `% number_of_shards` routing — that's why you can't just add primaries (contrast with [Consistent Hashing](../../basics/05-distributed-systems-theory/03-consistent-hashing.md)).

---

## Keeping search in sync with the primary database

The search engine is a **derived, secondary store**. The source of truth stays in Postgres/MySQL/etc.

| Approach | How | Problem |
|---|---|---|
| **Dual write** | App writes DB, then writes ES | ❌ One write can fail → silent drift; race conditions on order |
| **Transactional outbox** | Write row + "outbox event" in one DB txn; relay publishes to ES | ✅ Reliable; more moving parts. See [Transactional Outbox](../02-distributed-transactions/03-transactional-outbox.md) |
| **CDC** | Stream DB changes (WAL/binlog) → Kafka → indexer | ✅ Reliable, no app changes. See [Change Data Capture](../02-distributed-transactions/04-change-data-capture.md) |
| **Periodic batch reindex** | Rebuild index nightly | Stale data, but simple; still useful as a backfill |

```
 Postgres ──WAL──► Debezium ──► Kafka ──► indexer service ──► Elasticsearch
                                              (idempotent upserts by doc ID)
```

Use the DB's version/updated_at as the ES document version so out-of-order events don't overwrite newer data.

---

## Where it's used

| System | How it uses search |
|---|---|
| **Apache Lucene** | The Java library underneath Elasticsearch, OpenSearch, and Solr. |
| **Elasticsearch / OpenSearch** | Distributed Lucene with REST API; product search, log search (ELK stack), observability. |
| **Apache Solr** | Lucene-based search server; long used in e-commerce and enterprise search. |
| **PostgreSQL full-text** | `tsvector` + GIN index — good enough for many apps without a separate cluster. |
| **Typesense, Meilisearch** | Simpler search engines focused on instant, typo-tolerant search. |
| **Log platforms** | Index log lines for ad-hoc search ([Logs, Metrics, Traces](../06-reliability-and-observability/02-logs-metrics-traces.md)). |

---

## Gotchas

- **Not your primary database.** Treat ES as rebuildable from the source of truth.
- **Too many shards.** Each shard has overhead (memory, file handles). Thousands of tiny shards slow the cluster; aim for shards in the tens-of-GB range.
- **Deep pagination is costly.** `from=10000` makes every shard return 10,010 hits. Use `search_after` cursors.
- **Mapping explosions.** Dynamic mapping on arbitrary JSON keys creates thousands of fields. Define explicit mappings.
- **Changing analyzers requires reindexing.** Existing segments were built with the old analyzer.
- **Update-heavy data is expensive.** Every update = delete + reinsert + eventual merge.
- **Eventual consistency.** Users may not see their own write for ~1 s — design the UI around it.

Related: [Bloom Filters](03-bloom-filters.md) · [Write-Ahead Log](02-write-ahead-log.md) · [CQRS](../04-event-driven-architecture/03-cqrs.md)
