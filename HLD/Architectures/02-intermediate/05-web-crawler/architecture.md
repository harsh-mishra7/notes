# Web Crawler — Architecture

## Brief

**A web crawler starts from a set of seed URLs, downloads those pages, pulls out the links inside them, and keeps repeating — politely — until it has collected a large chunk of the web.**

Search engines (Google, Bing) use crawlers to build their index. Other uses: web archiving (Internet Archive), price monitoring, collecting training data, and checking for copyright or brand misuse.

The algorithm is a breadth-first search over a graph you can't see in advance. The hard part is doing it at **billions of pages** without crawling the same page twice, without getting stuck in traps, and without knocking small websites offline.

---

## The analogy that makes it click

**A web crawler is a team of librarians copying every book in a city whose libraries keep pointing to other libraries.**

- You hand the team a starting list of libraries (**seed URLs**).
- A librarian visits one, photocopies a book (**fetch**), and reads its bibliography to find more books in other libraries (**extract links**).
- New references go on a big to-do board (**URL frontier**). Before adding one, they check the "already copied" ledger (**URL dedup**) so nobody copies the same book twice.
- Some books are word-for-word copies of others with a new cover (**duplicate content**) — they're noticed and skipped.
- Each library has a sign at the door: "Rooms 3 and 4 are off-limits; one visitor per minute" (**robots.txt** and **politeness**). The team respects it, or they get banned.

---

## Requirements

### Functional

| # | Requirement |
|---|---|
| F1 | Given seed URLs, download pages over HTTP/HTTPS |
| F2 | Extract links from each page and add new ones to the crawl queue |
| F3 | Don't download the same URL twice (within a crawl cycle) |
| F4 | Detect pages whose **content** is a duplicate or near-duplicate of one already stored |
| F5 | Store raw pages (and metadata) for downstream consumers like the indexer |
| F6 | Re-crawl pages periodically so the copy stays fresh (popular / fast-changing pages more often) |

Scope: HTML only for now. Images, PDFs, and JavaScript rendering are extensions.

### Non-functional

| Property | Target |
|---|---|
| **Scale** | ~1 billion pages per month (an estimate for an interview-sized crawler) |
| **Politeness** | Never overload a single host — obey robots.txt and keep ~1 request at a time per host |
| **Robustness** | Bad HTML, timeouts, infinite redirect loops, spider traps, and crashed workers must not stop the crawl |
| **Extensibility** | Easy to add new content types or processing steps |
| **Prioritisation** | Important pages (high-quality sites, frequently changing pages) crawled first |
| **Latency** | Not user-facing — throughput matters, not per-request latency |

---

## Back-of-the-envelope estimation

**Assumptions** (stated, not measured):
- 1 billion pages downloaded per month
- Average HTML page size: **500 KB** (raw, uncompressed)
- Store pages for **5 years**
- ~1 month ≈ 30 days ≈ 2.6 million seconds

**Throughput**

```
QPS (pages/sec) = 1,000,000,000 / 2,600,000 s ≈ 400 pages/sec
Peak (×2)                                     ≈ 800 pages/sec
```

**Bandwidth**

```
400 pages/s × 500 KB = 200 MB/s ≈ 1.6 Gbps sustained (≈ 3.2 Gbps peak)
```

**Storage**

```
Per month: 1B × 500 KB = 500 TB
Per 5 years: 500 TB × 12 × 5 = 30 PB  (raw)
With ~5× compression (HTML compresses well): ~6 PB
```

**URL dedup set**

```
Unique URLs seen over time: say 10 billion
Avg URL ~100 bytes → storing them all exactly ≈ 1 TB
A Bloom filter at 1% false-positive rate needs ~10 bits per item
→ 10B × 10 bits ≈ 12.5 GB   (fits in RAM across a few machines)
```

**Number of fetchers**

```
If a fetch takes ~1 s end to end (DNS + connect + download), one worker thread
does ~1 page/s. For 800 pages/s at peak → ~800 concurrent fetches.
With async I/O, a single machine can hold hundreds of open connections,
so a handful to a few dozen fetcher machines is enough for this scale.
```

Takeaway: storage dominates, the network is real, and CPU is mostly spent on parsing and hashing.

---

## API design

A crawler has no public API — it's an internal batch system. The interfaces that matter are internal ones:

```
# Admin: add seeds or force a re-crawl
POST /admin/seeds
{ "urls": ["https://en.wikipedia.org/", "https://www.bbc.com/"], "priority": "high" }

# Frontier interface used by fetcher workers (often a queue client, not HTTP)
frontier.next_batch(worker_id, max=100)    → [ { url, host, priority, attempt } ]
frontier.add(urls[], source_url, depth)
frontier.ack(url, status, next_crawl_at)

# Event emitted after a page is stored (consumed by indexer, analytics, etc.)
topic: page.crawled
{
  "url": "https://example.com/a",
  "fetched_at": "2026-10-20T10:15:00Z",
  "http_status": 200,
  "content_hash": "9f2c...",
  "simhash": "0x8a3f19c2d41e07b5",
  "blob_key": "s3://crawl/2026/10/20/9f2c....html.gz",
  "out_links": 87
}
```

---

## Data model

| Data | Store | Why |
|---|---|---|
| **Raw page content** | [Object storage](../../../basics/06-building-blocks/06-object-storage.md) (S3-like), gzip'd, keyed by content hash | PBs of immutable blobs; cheap, durable, scales without effort |
| **URL metadata** (status, last crawl, next crawl, content hash) | Wide-column / key-value store (Cassandra, Bigtable, HBase), [sharded](../../../basics/04-databases/05-sharding-and-partitioning.md) by hash of URL | Billions of rows, simple key lookups, write-heavy |
| **"Seen URL" set** | [Bloom filter](../../../advanced/03-storage-internals/03-bloom-filters.md) in memory, backed by the URL metadata table | Fast "probably seen / definitely not seen" checks |
| **Content fingerprints** (exact hash + SimHash) | Key-value store / in-memory index | Detect duplicate pages |
| **URL frontier** | Queues ([message queues](../../../basics/06-building-blocks/05-message-queues.md) or custom disk-backed queues) | FIFO-ish work lists, partitioned by host |
| **robots.txt + DNS results** | [Cache](../../../basics/06-building-blocks/03-caching.md) (in-process + Redis) with TTL | Read on every fetch, changes rarely |

**URL metadata row**

```
url_hash (PK)     : 64-bit hash of normalised URL
url               : "https://example.com/a"
host              : "example.com"
last_crawled_at   : 2026-10-20T10:15:00Z
next_crawl_at     : 2026-10-27T10:15:00Z
http_status       : 200
content_hash      : "9f2c..."      (SHA-256 / MD5 of body)
simhash           : 0x8a3f19c2d41e07b5
change_count      : 3              (how often the content changed when re-crawled)
priority          : 0.82
```

---

## High-level architecture

```
                  ┌───────────────┐
                  │   Seed URLs   │
                  └───────┬───────┘
                          ▼
   ┌────────────────────────────────────────────────┐
   │                  URL FRONTIER                  │
   │  ┌───────────────┐        ┌──────────────────┐ │
   │  │ Prioritizer   │──────► │ Politeness router│ │
   │  │ (front queues)│        │ (back queues,    │ │
   │  │  F1 F2 ... Fn │        │  1 per host)     │ │
   │  └───────────────┘        └────────┬─────────┘ │
   └────────────────────────────────────┼───────────┘
                     ▲                  │ next URL for a host that is "ready"
                     │                  ▼
                     │        ┌──────────────────┐     ┌──────────────────┐
                     │        │  Fetcher workers │◄───►│ DNS resolver     │
                     │        │  (async HTTP)    │     │ + DNS cache      │
                     │        └───────┬──────────┘     └──────────────────┘
                     │                │      ▲
                     │                │      └────────► robots.txt cache
                     │                ▼
                     │        ┌──────────────────┐
                     │        │  Content parser  │  (validate HTML, normalise)
                     │        └───────┬──────────┘
                     │                ▼
                     │        ┌──────────────────┐     ┌──────────────────┐
                     │        │ Content dedup    │◄───►│ Fingerprint store│
                     │        │ (hash + SimHash) │     │ (hash, SimHash)  │
                     │        └───────┬──────────┘     └──────────────────┘
                     │        new?    │ duplicate → record + drop
                     │                ├──────────────────────────────┐
                     │                ▼                              ▼
                     │        ┌──────────────────┐         ┌──────────────────┐
                     │        │  Link extractor  │         │  Object storage  │
                     │        └───────┬──────────┘         │  (raw pages)     │
                     │                ▼                    └────────┬─────────┘
                     │        ┌──────────────────┐                  │ page.crawled event
                     │        │ URL filter       │                  ▼
                     │        │ (normalise, block│         ┌──────────────────┐
                     │        │  list, traps)    │         │ Indexer / other  │
                     │        └───────┬──────────┘         │ consumers        │
                     │                ▼                    └──────────────────┘
                     │        ┌──────────────────┐     ┌──────────────────┐
                     │        │ URL seen?        │◄───►│ Bloom filter +   │
                     │        │                  │     │ URL metadata DB  │
                     │        └───────┬──────────┘     └──────────────────┘
                     │   new URLs     │
                     └────────────────┘

        Re-crawl scheduler ── scans URL metadata for next_crawl_at <= now ──► Frontier
```

### Flow 1 — Crawling one page

1. The **frontier** hands a fetcher the next URL from a host that's allowed to be hit now (politeness).
2. The fetcher resolves the host via a **DNS cache** ([DNS](../../../basics/01-networking-fundamentals/04-dns.md) lookups are slow, often 10–200 ms, so caching matters a lot).
3. It checks the cached **robots.txt** for that host. Disallowed path → skip and mark it.
4. It downloads the page over [HTTP/HTTPS](../../../basics/01-networking-fundamentals/03-http-https.md) with a strict **timeout** and a **max size** (e.g. 10 MB). Redirects are followed up to a limit (e.g. 5) to avoid loops.
5. The **parser** checks the response is HTML, fixes broken markup, extracts the text.
6. **Content dedup** computes an exact hash and a SimHash. If it's a (near-)duplicate of something already stored → record "duplicate of X" and stop here.
7. Otherwise the page is written to **object storage**, URL metadata is updated, and a `page.crawled` event is published for the indexer.
8. The **link extractor** pulls out `<a href>` links and turns relative links into absolute ones.

### Flow 2 — Handling discovered links

1. **Normalise** each URL: lowercase scheme and host, remove default ports (`:80`, `:443`), remove `#fragments`, sort query parameters, strip known tracking parameters (`utm_*`).
2. **Filter**: drop blocked domains, unwanted file types (`.zip`, `.exe`), URLs that are too long or too deep (trap defence).
3. **Seen check**: ask the Bloom filter. "Definitely not seen" → new. "Maybe seen" → confirm in the URL metadata DB (or accept the small loss).
4. New URLs get a **priority score** and go into the frontier.

### Flow 3 — Re-crawling

1. A scheduler scans URL metadata for rows where `next_crawl_at <= now`.
2. Those URLs are re-added to the frontier. When fetched, the content hash is compared to the old one.
3. Changed → shorten the re-crawl interval. Unchanged → lengthen it (e.g. double it, up to a cap). News homepages end up re-crawled every few minutes; a static "About us" page every few weeks.

---

## Deep dives

### 1. The URL frontier: priority + politeness

The frontier isn't one queue. It has to answer two questions at once:
- **What's most important to crawl next?** (priority)
- **Which hosts can I hit right now without being rude?** (politeness)

A well-known design (from the Mercator crawler, also used in Alex Xu's book) splits it into two layers:

```
 new URLs
    │
    ▼
┌──────────────┐
│ Prioritizer  │  scores URL (PageRank-ish, site quality, change rate)
└──────┬───────┘
       ▼
 FRONT QUEUES (by priority)
 ┌────┐ ┌────┐ ┌────┐
 │ F1 │ │ F2 │ │ F3 │   F1 = highest
 └─┬──┘ └─┬──┘ └─┬──┘
   └──────┼──────┘
          ▼  biased selector: picks from F1 more often than F3
 ┌──────────────────┐
 │ Back-queue router│  host → back queue mapping table
 └──────┬───────────┘
        ▼
 BACK QUEUES (one host per queue)
 ┌───────────┐ ┌───────────┐ ┌───────────┐
 │ wiki.org  │ │ bbc.com   │ │ blog.xyz  │
 └─────┬─────┘ └─────┬─────┘ └─────┬─────┘
       ▼             ▼             ▼
 ┌────────────────────────────────────────┐
 │ Min-heap keyed by "earliest next fetch │
 │ time" per host                         │
 └───────────────┬────────────────────────┘
                 ▼
          fetcher workers
```

- A worker pops the host whose `next_allowed_time` is earliest, takes one URL from its back queue, fetches, then sets `next_allowed_time = now + delay`.
- The delay can be fixed (e.g. 1 s), taken from `Crawl-delay` in robots.txt, or scaled to how slow the server responded (e.g. 10× the last response time). This is a per-host [rate limiter](../../../basics/06-building-blocks/07-rate-limiter.md).
- Back off further on `429` or `503` responses.

| Option | How | Pros | Cons |
|---|---|---|---|
| **Single FIFO queue** | Plain BFS | Simple | ❌ Hammers one host with hundreds of its own links in a row; no priority |
| **Priority queue only** | Sort by score | Important pages first | ❌ Still no politeness |
| **Per-host queues only** | One queue per host, round robin | Polite | No notion of importance |
| **Front (priority) + back (per-host) queues** ✅ | Two layers above | Polite *and* prioritised | More moving parts |

**Recommendation:** front + back queues. Most of the frontier lives on **disk** (billions of URLs won't fit in RAM); only the heads of the queues are buffered in memory.

### 2. Distributing the work: partition by host

With many crawler machines, who crawls what?

| Option | Pros | Cons |
|---|---|---|
| Any worker takes any URL from a shared queue | Simple load balancing | Two machines may hit the same host at once → politeness breaks; robots/DNS caches duplicated everywhere |
| **Partition by host** with [consistent hashing](../../../basics/05-distributed-systems-theory/03-consistent-hashing.md) ✅ | One machine owns each host → politeness is a local decision; robots.txt and DNS caches stay local and warm | Huge hosts (a big news site) can create a hot partition |

```
 hash("bbc.com")  ──► ring ──► Crawler node 3
 hash("wiki.org") ──► ring ──► Crawler node 1

 Node 1 discovers a link to bbc.com → forwards it to Node 3's frontier
```

Consistent hashing means adding a node only moves ~1/N of the hosts. Because each host belongs to exactly one node, you mostly avoid needing [distributed locks](../../../advanced/01-consensus-and-coordination/04-distributed-locks.md) to stop two workers grabbing the same URL — ownership already decides that. (A lease/lock is still useful when a node dies and its hosts are reassigned.)

Very large hosts can be split by `host + path prefix`, but they're still limited by the politeness delay, so a single site never becomes truly "hot" in CPU terms — it just takes a long time.

### 3. URL dedup: "have I seen this URL?"

At 10B URLs, a lookup per extracted link (~100 links/page × 400 pages/s = **40,000 checks/s**) must be fast.

| Option | Memory | Speed | Errors |
|---|---|---|---|
| Hash set of full URLs in RAM | ~1 TB | Fast | None, but too big for one box |
| Lookup in the URL DB for every link | Disk | Slow (40k random reads/s) | None |
| **Bloom filter** ✅ (+ DB as backup) | ~12.5 GB at 1% FP | Very fast | False positives: ~1% of new URLs wrongly skipped |
| Store 64-bit hash of URL in a sorted set | 80 GB | Fast | Tiny collision rate |

A [Bloom filter](../../../advanced/03-storage-internals/03-bloom-filters.md) never says "not seen" for a seen URL, so you never crawl twice because of it. A false positive means you skip a new URL — usually fine for a crawler (it'll likely be discovered again from another link, or you can confirm "maybe" answers against the DB).

**Recommendation:** Bloom filter partitioned by host (fits the host partitioning above), with a DB check for "maybe" answers on high-priority URLs only.

### 4. Content dedup: exact and near-duplicate pages (SimHash)

Different URLs often serve the **same** page: `http` vs `https`, `www` vs bare domain, mirrors, printer-friendly versions, session IDs in URLs. Studies of the web have repeatedly found a large fraction of pages are duplicates or near-duplicates.

**Exact duplicates:** hash the page body (MD5/SHA-256). Same hash → same content. Cheap, but one changed character (a timestamp, an ad) gives a totally different hash.

**Near-duplicates: SimHash** *(not covered elsewhere in these notes, so explained here)*

SimHash (Charikar, 2002; used by Google for near-duplicate web detection) is a fingerprint where **similar documents get similar hashes** — the opposite of a normal hash.

How it works:

```
1. Split the page text into features (words or 3-word shingles), with weights
   (e.g. how often each appears).

2. Hash each feature to 64 bits.

3. Keep a vector V of 64 counters, all zero.
   For each feature, for each bit i:
        bit i of its hash is 1 → V[i] += weight
        bit i of its hash is 0 → V[i] -= weight

4. Final fingerprint: bit i = 1 if V[i] > 0 else 0.

   features:   "breaking"  "news"  "today" ...
   hash bits:   1 0 1 1 ...  0 0 1 1 ...  1 0 0 1 ...
   V:          +3 -3 +1 +3 ...
   SimHash:     1  0  1  1 ...
```

Changing a few words only nudges a few counters, so only a few bits flip. Two pages are **near-duplicates if their SimHashes differ in ≤ k bits** (Hamming distance; k = 3 for 64-bit hashes is the value reported by Google's 2007 paper on web crawling).

Finding "any stored fingerprint within 3 bits" among billions: split the 64 bits into blocks (e.g. 4 blocks of 16). If two hashes differ in ≤ 3 bits, at least one block must match exactly — so index each block separately, look up candidates by exact block match, then check full Hamming distance on the few candidates.

| Option | Catches | Cost |
|---|---|---|
| Compare full text | Exact only | ❌ Way too slow |
| Exact hash (MD5/SHA) | Byte-identical pages | Tiny |
| **SimHash** ✅ | Near-duplicates (ads, dates, small edits) | 64 bits per page + block index |
| MinHash + LSH | Near-duplicates by set overlap (Jaccard) | More storage, more tunable |

**Recommendation:** exact hash first (cheap), SimHash second.

### 5. Robustness: traps, failures, and bad servers

| Problem | Defence |
|---|---|
| **Spider traps** — infinite calendars (`/2026/10/21`, `/2026/10/22`...), endless session-ID URLs, `a/b/a/b/a/b/` | Max URL length, max path depth, max pages per host per crawl cycle, detect repeating path segments |
| **Slow / hung servers** | Connect + read [timeouts](../../../basics/05-distributed-systems-theory/04-idempotency-retries-timeouts.md) (e.g. 5 s / 30 s), max body size |
| **Transient errors (5xx, timeouts)** | Retry with exponential backoff, limited attempts, then park the URL with a later `next_crawl_at` |
| **Redirect loops** | Max 5 redirects; track visited chain |
| **Fetchers faster than parsers** | Bounded queues between stages — [backpressure](../../../advanced/04-event-driven-architecture/05-backpressure.md) slows fetching rather than running out of memory |
| **Crawler node crash** | Frontier is disk-backed and checkpointed; URLs leased to a worker go back to the queue if not acked in time (fetching is naturally idempotent — re-downloading a page is harmless) |
| **Malicious / huge content** | Size caps, content-type checks, sandboxed parsing |

---

## Scaling, bottlenecks & failures

| What breaks first | Why | Fix |
|---|---|---|
| **DNS resolution** | Public resolvers are slow and rate-limit you; many standard resolver libraries are blocking | Local caching resolver per node, async DNS, cache per host with TTL |
| **Frontier memory** | Billions of URLs | Disk-backed queues, only queue heads in RAM |
| **URL seen-check** | 40k+ checks/s | Partitioned Bloom filters in RAM |
| **Storage write throughput** | ~200 MB/s of blobs | Object storage scales horizontally; batch small pages into larger files (WARC-style) to cut per-object overhead |
| **Politeness limits throughput** | Few huge hosts with many URLs | Crawl **many hosts in parallel** rather than one host faster; total throughput comes from breadth |
| **Parser CPU** | HTML parsing and hashing | Separate parser pool, scale independently of fetchers |
| **Node failure** | Its hosts stop being crawled | Consistent hashing moves its hosts to neighbours; frontier and Bloom filter shards are checkpointed to storage |

**Geography:** crawlers can be deployed in several regions so each fetches hosts that are network-close, reducing latency per fetch.

**Downstream:** stored pages feed the indexer (building an [inverted index](../../../advanced/03-storage-internals/05-search-engines-and-inverted-index.md)), usually via the `page.crawled` event stream and large batch jobs.

---

## Trade-offs summary

| Decision | Chosen | Gave up |
|---|---|---|
| Frontier design | Front (priority) + back (per-host) queues | Simplicity of one queue |
| Work distribution | Partition by host (consistent hashing) | Perfectly even load — big hosts make some partitions heavier |
| URL dedup | Bloom filter | ~1% of new URLs may be skipped (false positives) |
| Content dedup | Exact hash + SimHash | Occasional false "near-duplicate" on very similar but different pages |
| Page storage | Object storage, compressed | Fast random access to page text (needs a separate index) |
| Freshness | Adaptive re-crawl intervals | Some pages are stale between crawls |
| Rendering | HTML only, no JavaScript execution | Content that only appears after JS runs (would need headless browsers — far more CPU) |

---

## Interview checklist

- Clarify scope: HTML only? How many pages/month? Freshness needs? Store pages for how long?
- Estimate: ~400 pages/s, ~1.6 Gbps, ~500 TB/month raw → storage dominates.
- Draw the loop: frontier → fetch → parse → dedup → store → extract links → filter → seen? → frontier.
- **Politeness:** robots.txt, one connection per host, per-host delay → front/back queue frontier.
- **Partition by host** with consistent hashing — makes politeness and caching local.
- **URL dedup** with a Bloom filter; know what a false positive costs here.
- **Content dedup** with hashes + SimHash for near-duplicates.
- **DNS caching** as a non-obvious bottleneck.
- Robustness: timeouts, retries with backoff, spider traps, redirect limits, size caps.
- Re-crawl strategy based on how often pages change.
- Mention extensions: JS rendering, images/PDFs, multi-region crawling.
