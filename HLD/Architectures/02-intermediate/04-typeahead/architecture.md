# Typeahead / Search Autocomplete — Architecture

## Brief

**Typeahead suggests the most likely completions of what you're typing — on every keystroke, in well under a tenth of a second.**

Type "how to b" and you see "how to boil eggs", "how to be happy", "how to bake bread". The system has two halves: an **offline** half that counts what people search for and builds a compact "prefix → top suggestions" index, and an **online** half that answers prefix lookups from memory, extremely fast.

---

## The analogy that makes it click

**Typeahead is a librarian who has memorised the top 10 requests for every possible opening.**

- You say "Har..." and before you finish, she says "Harry Potter? Harvard? Harbour tides?" She doesn't search the shelves — she already has a **cheat sheet** for "Har". → **precomputed top-K per prefix**
- Every night she reads the day's request log and updates the cheat sheets. → **offline batch rebuild**
- When a big event happens, she pencils in a new hot request mid-day without waiting for the night. → **real-time trending layer**
- There are so many cheat sheets that they're split across several librarians by first letters. → **sharding by prefix**

---

## Requirements

### Functional

| Requirement | Notes |
|---|---|
| Return **top K (e.g. 5–10) suggestions** for a prefix | Ranked mainly by popularity |
| Update on **every keystroke** | Prefix match only (no mid-word matching in v1) |
| **Freshness** | New popular queries appear within hours; trending ones within minutes (stretch) |
| **Filtering** | No offensive / unsafe suggestions |
| Optional **personalisation** | User's own recent searches shown first |

### Non-functional

| Requirement | Target |
|---|---|
| **Latency** | p99 < ~100 ms end-to-end, so server-side budget is tens of ms ([latency vs throughput](../../../basics/03-core-scalability-concepts/02-latency-vs-throughput.md)) |
| **Availability** | High; if typeahead fails, search still works — it's an enhancement |
| **Scale** | Very high read QPS (one request per keystroke) |
| **Consistency** | Not critical — slightly stale suggestions are fine |

Out of scope: the actual search results page, spell correction (mention as an extension).

---

## Back-of-the-envelope estimation

**Assumptions (estimates):**
- 500M searches/day
- Average query ≈ 20 characters; with client-side debouncing, ~**6 suggest requests per search** (not 20)
- Response ≈ 10 suggestions × ~30 B ≈ 300 B + overhead ≈ **1 KB**

| Quantity | Arithmetic | Result |
|---|---|---|
| Suggest requests/day | 500M × 6 | **3B/day** |
| Average QPS | 3B / 86,400 | **~35K/s** |
| Peak QPS (assume 3×) | 35K × 3 | **~100K/s** |
| Outbound bandwidth | 100K/s × 1 KB | **~100 MB/s at peak** |
| Query log writes | 500M/day × ~100 B | **~50 GB/day** of raw logs |

**Index size:**
- Suppose we keep the **top 10M distinct queries** (the long tail of one-off queries is useless for suggestions).
- Average query 20 chars → each contributes up to 20 prefixes, but prefixes are heavily shared. Rough upper bound: 10M × 20 = 200M prefix entries; real count is lower due to sharing — say **~100M prefixes** (estimate).
- If each prefix stores top-10 suggestion IDs (10 × 8 B) + overhead ≈ 100 B → 100M × 100 B ≈ **10 GB**.

**Takeaway:** the whole suggestion index **fits in RAM** on a single machine (or a few shards). The challenge is **QPS and latency**, plus keeping the counts fresh — not storage.

---

## API design

One read endpoint ([API styles](../../../basics/02-client-server-and-apis/02-api-styles.md)); simple GET so it's cacheable by browsers and CDNs.

```http
GET /v1/suggest?q=how%20to%20b&limit=8&locale=en-US

200 OK
Cache-Control: public, max-age=300
{
  "prefix": "how to b",
  "suggestions": [
    { "text": "how to boil eggs",  "score": 98213 },
    { "text": "how to be happy",   "score": 77120 },
    { "text": "how to bake bread", "score": 65002 }
  ]
}
```

- **Normalise the prefix** before lookup and caching: lowercase, trim, collapse spaces → better cache hit ratio.
- Personal suggestions (user's own history) come from a separate, non-cacheable call — or are merged client-side — so the main response stays shareable across users.

Query logging is not a public endpoint: the search service emits a `query_submitted` event when the user actually searches.

```json
{ "query": "how to boil eggs", "user_id": "u_42", "locale": "en-US", "ts": 1792000000 }
```

**Client-side behaviour matters as much as the server:**
- **Debounce** (~100–150 ms): only send a request once the user pauses.
- Cancel in-flight requests when a new keystroke arrives.
- Cache responses locally: backspacing to "how to" reuses the earlier result.
- Optionally prefetch: one response for "ho" can include enough to filter locally for "how".

---

## Data model

**Offline / source data:**

```
query_log (raw, append-only, in object storage / data lake; columnar files e.g. Parquet)
  query | user_id | locale | ts

query_counts (aggregated)
  query | locale | count_7d (time-decayed) | last_seen | blocked (bool)
```

Analysing logs is a scan of a couple of columns over billions of rows → [columnar storage](../../../advanced/03-storage-internals/04-row-vs-columnar-storage.md) is the right fit.

**Serving data:** a **prefix → top-K** mapping, held in memory. Two equivalent physical forms:

```
Form A: in-memory trie on suggest servers (each node caches its top-K)

Form B: flat key-value (Redis / RocksDB-backed KV / in-process hash map)
  key:   "en:how to b"
  value: ["how to boil eggs", "how to be happy", "how to bake bread", ...]
```

| Data | Store | Why |
|---|---|---|
| Raw query logs | Object storage / data lake, columnar | Cheap, huge, scanned in batch |
| Aggregated counts | Distributed table (warehouse / KV) | Input to the index builder |
| Prefix → top-K index | In memory (trie or KV), replicated | Lookups in microseconds |
| Blocklist | Small SQL table, loaded into memory | Filter unsafe suggestions |

---

## High-level architecture

```
                         ONLINE (serve)                                   
  ┌────────┐  debounce  ┌──────┐  miss  ┌──────────────┐  ┌──────────────────────┐
  │ Client │───────────►│ CDN  │───────►│ LB / Gateway │─►│ Suggest service      │
  │ (local │◄───────────│ edge │◄───────│              │◄─│ (stateless; routes   │
  │ cache) │  top-K     │cache │        └──────────────┘  │  by prefix to shard) │
  └───┬────┘            └──────┘                          └───┬──────────────┬───┘
      │                                                       │              │
      │ user submits search                                   ▼              ▼
      │                                         ┌──────────────────┐ ┌────────────────┐
      ▼                                         │ Prefix index     │ │ Trending layer │
  ┌──────────────┐                              │ shards (a–f,     │ │ (recent top-K  │
  │ Search svc   │                              │ g–m, ...) each   │ │  per prefix)   │
  └──────┬───────┘                              │ replicated, RAM  │ └───────▲────────┘
         │ query_submitted event                └────────▲─────────┘         │
         ▼                                               │ load new snapshot │
  ┌──────────────┐                                       │                   │
  │    Kafka     │──────────────────────────┐            │                   │
  │ query events │                          │            │                   │
  └──────┬───────┘                          ▼            │                   │
         │                       ┌───────────────────┐   │                   │
         │                       │ Stream processor  │───┼───────────────────┘
         │                       │ (windowed counts, │   │   minutes-fresh
         ▼                       │  count-min top-K) │   │
  ┌──────────────┐               └───────────────────┘   │
  │ Data lake    │                                       │
  │ (raw logs,   │     ┌──────────────────────────────┐  │
  │  columnar)   │────►│ Batch job (daily / hourly)   │──┘  hours-fresh
  └──────────────┘     │ aggregate → decay → filter → │     immutable index
                       │ build prefix→top-K snapshot  │     snapshot in object
                       └──────────────────────────────┘     storage, then loaded
                         OFFLINE (build)
```

### Flow 1 — Read path (a keystroke)

1. User types "how to b". After the debounce, the client checks its local cache; miss → `GET /v1/suggest?q=how to b`.
2. The [CDN](../../../basics/06-building-blocks/04-cdn.md) edge checks its cache keyed by the normalised prefix + locale. Popular prefixes are almost always hits.
3. On a miss, the suggest service routes to the shard owning "how to b" and reads its top-K from memory (microseconds).
4. It optionally merges the trending layer's top-K for that prefix, applies the blocklist, and returns.
5. Total server work: one hash/trie lookup. Most of the 100 ms budget is network.

### Flow 2 — Write path (learning from searches)

1. User submits a search → search service emits `query_submitted` to Kafka. (We count **submitted** searches, not every keystroke — partial prefixes aren't intent.)
2. Events land in the data lake (raw logs) and feed the stream processor.
3. **Batch job** (e.g. daily, or hourly): aggregate counts per query with time decay, drop rare and blocked queries, build the prefix → top-K index, write an immutable snapshot.
4. Suggest servers **load the new snapshot** in the background and swap atomically (blue/green). No in-place updates on the serving path.
5. **Stream processor** (minutes): maintains top-K for recent windows to catch spikes — the trending layer.

---

## Deep dives

### 1. Trie vs inverted index vs prefix hash table

First, what a trie is (there's no note on it in the repo).

**A trie (prefix tree)** stores strings character by character. Each node is a prefix; each edge adds one character. All strings sharing a prefix share the path from the root.

```
                    (root)
                   /      \
                  b        c
                  |        |
                  e        a          node "be" = prefix "be"
                 / \       |
                e   s      t  ── "cat"  (count 900)
                |   |      |
                r   t      s  ── "cats" (count 300)
                |   |
           "beer"   "best"
           (500)    (1200)
```

- Lookup for prefix "be" walks 2 nodes → O(length of prefix).
- Naively, to find the top-K completions you'd then traverse the **entire subtree** under "be" and sort by count — far too slow for a short prefix like "a" whose subtree holds millions of queries.

**The key optimisation: cache the top-K at every node.** Each node stores the K most popular completions beneath it. A lookup becomes: walk to the node, return its list. No subtree traversal.

```
node "be"  → top-2: [best (1200), beer (500)]
node "c"   → top-2: [cat (900), cats (300)]
node "bes" → top-2: [best (1200)]
```

Costs: more memory (K entries per node) and updates are expensive (a count change must bubble up to every ancestor's top-K) — which is fine because we **rebuild offline** rather than update in place.

Other optimisations: compress single-child chains (**radix tree**), store suggestion IDs instead of full strings, and cap prefix length (nobody needs suggestions for a 60-char prefix — beyond ~20–30 chars, return nothing or fall back to search).

**Comparing the options:**

| Option | How a lookup works | Pros | Cons |
|---|---|---|---|
| **Trie with top-K per node** | Walk prefix → read cached list | Compact (shared prefixes), O(prefix length) | Custom data structure; in-place updates are tricky; sharding needs care |
| **Prefix hash table** (KV: prefix → top-K) | One hash lookup | Dead simple; fits Redis/any KV; trivially sharded | More memory (every prefix stored as a full key); rebuild same as trie |
| **Inverted index** with edge n-grams ([search engines & inverted index](../../../advanced/03-storage-internals/05-search-engines-and-inverted-index.md)) | Index "h", "ho", "how"... as terms; query + sort by popularity | Off-the-shelf (Elasticsearch); supports fuzzy, mid-word, filters | Heavier per query; harder to hit tight p99 at very high QPS; bigger index |

**Recommendation:** conceptually, a **trie with top-K cached per node**, built offline. Physically, flattening it into a **prefix → top-K key-value map** is often simpler to shard, replicate, and cache — and gives the same O(1)-ish reads. Mention the inverted index as the right choice when you need fuzzy matching or rich filtering (e.g. e-commerce product search-as-you-type), where a search engine is already in place.

### 2. Building and updating the index (batch + stream)

Batch processing has no note in the repo, so briefly: a **batch job** reads a large, bounded dataset (yesterday's logs), computes over all of it (MapReduce/Spark style: map each log line to `(query, 1)`, reduce by summing per query), and writes an output. It's slow (minutes to hours) but simple, cheap, and easy to re-run from scratch if there's a bug.

| Approach | Freshness | Complexity | Verdict |
|---|---|---|---|
| Update trie in place on every search | Real time | ❌ Write contention on hot nodes; locks on the read path; top-K bubbling | Avoid |
| **Periodic batch rebuild** | Hours | Simple, reproducible, read path stays lock-free | ✅ Backbone |
| **Batch + streaming trending layer** | Minutes for spikes | Two pipelines to run | ✅ If freshness matters |

**Batch pipeline:**

```
raw logs ──► count per (query, locale) ──► apply time decay ──► drop count < threshold
         ──► drop blocklisted / unsafe ──► generate prefixes, keep top-K per prefix
         ──► write immutable snapshot (versioned) ──► servers hot-swap
```

- **Time decay**: weight recent searches more, e.g. `score = Σ count_day × 0.9^(days_ago)`, so last month's fad fades.
- **Thresholds** remove the long tail and protect privacy (a query searched once may contain personal info).

**Streaming trending layer** ([stream processing](../../../advanced/04-event-driven-architecture/04-stream-processing.md)): a sliding/hopping window (say, last 1 hour) counting queries. Counting every distinct query exactly is memory-hungry, so use a **count-min sketch** — a small fixed-size 2-D array of counters with several hash functions (same "hash into a bit/counter array" idea as [bloom filters](../../../advanced/03-storage-internals/03-bloom-filters.md), but storing counts). It may *overestimate* a count slightly, never underestimate, and uses a fixed amount of memory. Pair it with a small heap to track the top-K heavy hitters. The [hot keys note](../../../advanced/07-multi-region-and-scale/04-hot-keys-and-hot-partitions.md) uses the same technique to detect hot keys.

At read time, merge: `final = batch top-K ∪ trending top-K`, re-ranked with a boost for trending.

### 3. Sharding and hot prefixes

The index may fit on one box, but QPS won't — and the index grows with languages/locales. Options ([sharding & partitioning](../../../basics/04-databases/05-sharding-and-partitioning.md)):

| Strategy | How | Problem |
|---|---|---|
| By first letter (`a–f`, `g–m`, ...) | Range partition on prefix | ❌ Skewed: far more queries start with "s" or "c" than "x" or "z" |
| **By ranges computed from actual traffic** | Split the key space so each shard gets ~equal load | Must rebalance as traffic shifts |
| By hash of the full prefix | `hash("how to b") % N` | Even spread; every keystroke may hit a different shard (fine — each lookup is independent) |
| **Replicate everything** (no sharding) | Each server holds the full index | Simplest, if it fits in RAM — ~10 GB per locale does |

**Recommendation:** if the per-locale index fits in RAM (it usually does by our estimate), **don't shard the data — replicate it** and scale reads with more replicas ([replication](../../../basics/04-databases/04-replication.md)). Shard by locale first. Only shard within a locale (by hashed prefix or traffic-balanced ranges) once the index outgrows one machine.

**Hot prefixes:** single letters and "how to", "what is" get enormous traffic ([hot keys & hot partitions](../../../advanced/07-multi-region-and-scale/04-hot-keys-and-hot-partitions.md)). They're also the most cacheable:
- Precompute and pin 1–2 character prefixes in every server's process memory.
- Let the CDN and browser absorb them (`Cache-Control: max-age=300`).
- Replication spreads whatever reaches the origin.

### 4. Caching at every layer

Suggestions are the same for everyone (minus personalisation), change slowly, and follow a heavy power law — ideal for [caching](../../../basics/06-building-blocks/03-caching.md).

| Layer | What | TTL (estimate) |
|---|---|---|
| Browser / app | Responses for prefixes this user typed | Session / minutes |
| CDN edge | Normalised `(prefix, locale)` responses | Minutes |
| Suggest server | Hot prefixes in-process | Until next snapshot |
| Index itself | Already in RAM | — |

Because a snapshot is immutable, cached entries are invalidated simply by **including the snapshot version** in the cache key, or by short TTLs. Trending boosts tolerate a few minutes of cache staleness.

### 5. Ranking, filtering, personalisation

- **Base score:** time-decayed popularity per locale/region.
- **Filtering:** blocklist (hate, adult, violent, personal data) applied at build time **and** at serve time (so a newly blocked term disappears without waiting for a rebuild).
- **Personalisation:** the user's own recent searches (small per-user list in a KV store) merged in front of global suggestions. Kept separate so the global response stays cacheable.
- **Extensions to mention:** spell tolerance ("hwo to" → "how to") via edit-distance or the inverted-index approach; context (location, trending in your country).

---

## Scaling, bottlenecks & failures

| What breaks | Why | Fix |
|---|---|---|
| **Read QPS** | One request per keystroke | Client debounce + local cache, CDN, replicas of in-memory index |
| **Hot prefixes** | "a", "how to" dominate | Pin in process memory, CDN caching, replicate |
| **Tail latency** | GC pauses, network | Keep index off-heap or in compact arrays; hedge requests to two replicas; tight timeouts — return nothing rather than late |
| **Index rebuild failure** | Bad job, corrupt output | Keep last good snapshot; validate (size, sample lookups) before swap; versioned rollback |
| **Snapshot loading** | Swapping a 10 GB index | Load in background, atomic pointer swap, roll across replicas gradually |
| **Stream processor lag** | Trend spike | Trending is optional — degrade to batch-only suggestions |
| **Log pipeline volume** | 50 GB/day raw | Columnar storage, sampling for very common queries |
| **Whole service down** | — | Client hides the dropdown; search still works (graceful degradation) |

---

## Trade-offs summary

| Decision | Chosen | Gave up |
|---|---|---|
| Index structure | Trie / prefix map with precomputed top-K | Memory (K per prefix); cheap in-place updates |
| Freshness | Batch rebuild + streaming trending layer | Simplicity of one pipeline; perfectly real-time counts |
| Counting trends | Count-min sketch | Exact counts (small overestimates possible) |
| Distribution | Replicate full index per locale; shard only if needed | Unlimited index size per locale |
| Match type | Prefix only | Mid-word and fuzzy matches (inverted index would give them) |
| Caching | Aggressive at client, CDN, server | Suggestions may lag a few minutes |
| Personalisation | Separate call / client merge | One-request simplicity |
| Failure mode | Return empty fast | Showing *something* during an outage |

---

## Interview checklist

- Clarify: top-K size, prefix-only vs fuzzy, freshness needs, personalisation, languages
- Estimate QPS **per keystroke** and note debouncing cuts it a lot
- Show the index **fits in memory** → the problem is latency and QPS, not storage
- Explain the **trie**, and why you **cache top-K at each node**
- Mention prefix hash map as the flattened equivalent; inverted index when fuzzy/filters are needed
- Split **offline build** (batch: aggregate, decay, filter, build snapshot) from **online serving** (read-only, in-memory)
- Atomic snapshot swap; no writes on the read path
- **Trending** via stream processing + count-min sketch + top-K heap
- Hot prefixes → CDN, browser cache, in-process pinning, replicas
- Sharding: by locale first; replicate before you shard; avoid naive first-letter ranges
- Blocklist at build and serve time; personal history kept separate
- Fail fast and quietly — typeahead is an enhancement
