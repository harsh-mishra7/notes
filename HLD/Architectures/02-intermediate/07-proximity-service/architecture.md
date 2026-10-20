# Proximity Service (Yelp / Nearby Places) — Architecture

## Brief

**A proximity service answers "what's near me?" — given a location and a radius, it returns nearby businesses (restaurants, gas stations, hotels), ranked and fast.**

Yelp, Google Maps' "restaurants nearby", and the "find a store" page on a retailer's site are all proximity services. Users read constantly; business owners update rarely.

The interesting part isn't the CRUD — it's **geospatial indexing**: a normal database index is great at "where `price` = 3" but bad at "within 2 km of this point". This note explains geohash, quadtree, S2, and H3 from scratch, because the rest of the design falls out of that choice.

---

## The analogy that makes it click

**A proximity service is a city map cut into a grid of numbered squares.**

You want coffee within a 10-minute walk. Instead of measuring the distance to every café in the city, you look up which square you're standing in, grab the list of cafés in **your square and the 8 squares around it**, then measure only those few.

- Dense downtown? Use **smaller squares** so each one has a manageable list.
- Empty countryside? Big squares are fine.
- The **square number** is the index. Finding "near me" becomes "look up a few square numbers" — something any database or cache does in a millisecond.

Every geospatial index (geohash, quadtree, S2, H3) is a different way of cutting the map into squares (or hexagons) and numbering them.

---

## Requirements

### Functional

| # | Requirement |
|---|---|
| F1 | Search businesses near a location `(lat, lng)` within a radius (e.g. 0.5, 1, 2, 5, 20 km) |
| F2 | Optional filters: category ("pizza"), open now, rating |
| F3 | View business details (name, address, hours, photos, rating) |
| F4 | Business owners add / update / delete a business |
| F5 | Updates don't need to appear instantly — **next day** is acceptable (common interview assumption) |

### Non-functional

| Property | Target |
|---|---|
| **Latency** | p99 search < ~200 ms; users pan the map and expect instant results ([latency vs throughput](../../../basics/03-core-scalability-concepts/02-latency-vs-throughput.md)) |
| **Read/write ratio** | Extremely read-heavy (searches ≫ business edits) |
| **Availability** | High — searches should keep working even if business edits are temporarily down |
| **Scale** | Global, with traffic heavily concentrated in big cities |
| **Privacy** | User location is sensitive — don't store more than needed |

---

## Back-of-the-envelope estimation

**Assumptions** (interview-style estimates):
- 100 million daily active users
- Each user does 5 searches per day
- 200 million businesses worldwide
- One business record ≈ 1 KB (excluding photos)

**Search QPS**

```
100M × 5 = 500M searches/day
500M / 86,400 s ≈ 5,800 QPS average
Peak (×3, lunchtime/evening in big cities) ≈ 17,000 QPS
```

**Business writes**

```
Say 1% of businesses change something per day:
2M updates / 86,400 ≈ 23 writes/sec   → tiny
```

**Storage**

```
Business data: 200M × 1 KB = 200 GB  → fits on one DB server; replicate for reads
Photos: in object storage behind a CDN — separate problem
```

**Geo index size**

```
Geohash index: 200M rows × (8 B id + ~8 B geohash + overhead) ≈ 200M × ~30 B ≈ 6 GB
Quadtree (≤100 businesses per leaf):
   ~2M leaves × (100 ids × 8 B + node overhead) ≈ 2M × ~850 B ≈ 1.7 GB
```

**Takeaway:** the whole geo index fits **in the memory of a single server**. So we don't need to shard the index for size — we **replicate** it for read throughput. That's the most important number in this design.

---

## API design

A plain REST API ([API styles](../../../basics/02-client-server-and-apis/02-api-styles.md)) — simple GETs are cacheable and easy to call from mobile.

### Search nearby

```
GET /v1/search/nearby?lat=37.7764&lng=-122.4172&radius=2000&category=coffee&limit=20&cursor=abc

200 OK
{
  "results": [
    {
      "business_id": "b_8812",
      "name": "Blue Door Coffee",
      "lat": 37.7771, "lng": -122.4160,
      "distance_m": 128,
      "rating": 4.6,
      "category": "coffee",
      "is_open": true
    },
    ...
  ],
  "next_cursor": "eyJvZmZzZXQiOjIwfQ==",
  "total_estimate": 143
}
```

- `radius` in metres, capped (e.g. ≤ 20 km).
- Return only what the list/map pin needs; the detail page is a separate call.
- Cursor-based pagination so scrolling a long list doesn't re-run an offset scan.

### Business endpoints

```
GET    /v1/businesses/{id}          → full details
POST   /v1/businesses               → create  (owner auth required)
PUT    /v1/businesses/{id}          → update
DELETE /v1/businesses/{id}          → delete
```

---

## Data model

### Business table (source of truth)

```
business
─────────────────────────────────────────────
business_id   BIGINT  PK
name          TEXT
address       TEXT
city, country TEXT
lat           DOUBLE
lng           DOUBLE
category      TEXT
rating        DECIMAL
hours         JSON
updated_at    TIMESTAMP
```

### Geo index table

```
geo_index
─────────────────────────────────────────────
geohash       CHAR(6..9)   ← part of PK, indexed
business_id   BIGINT       ← part of PK
PRIMARY KEY (geohash, business_id)
```

One row per business. Because geohashes are **prefix-hierarchical**, a B-tree index on `geohash` answers "everything in cell `9q8yy`" as a range scan: `WHERE geohash LIKE '9q8yy%'` ([why a B-tree handles prefix ranges](../../../basics/04-databases/02-indexing.md)).

### Which store and why

| Data | Store | Why |
|---|---|---|
| Businesses | Relational DB (Postgres/MySQL) with read replicas | Structured, modest size (200 GB), low write rate; [SQL fits well](../../../basics/04-databases/01-sql-vs-nosql.md) and [replicas](../../../basics/04-databases/04-replication.md) absorb reads |
| Geo index | Same DB table **or** in-memory in each search server | Only ~6 GB; in-memory gives the lowest latency |
| Hot search results / business objects | Redis ([caching](../../../basics/06-building-blocks/03-caching.md)) | Same cells are searched over and over |
| Text + category search | Elasticsearch/OpenSearch (optional) | Full-text on names/menus with geo filters ([inverted index](../../../advanced/03-storage-internals/05-search-engines-and-inverted-index.md)) |
| Photos | Object storage + [CDN](../../../basics/06-building-blocks/04-cdn.md) | Large static blobs served near users |

**Off-the-shelf alternatives:** PostGIS (Postgres extension with R-tree/GiST spatial indexes), Redis `GEOADD` / `GEOSEARCH` (stores a 52-bit geohash as the score in a sorted set), and Elasticsearch `geo_point` queries. In an interview, design the index yourself, then mention these.

---

## High-level architecture

```
                  ┌──────────────────────────┐
  Mobile / Web ──►│ CDN (photos, static map) │
       │          └──────────────────────────┘
       ▼
 ┌──────────────────┐
 │  Load balancer   │
 └────────┬─────────┘
          │ /search/*                       │ /businesses/*
          ▼                                 ▼
 ┌─────────────────────┐         ┌──────────────────────┐
 │ Location-Based      │         │  Business service    │
 │ Service (LBS)       │         │  (CRUD, owner auth)  │
 │ stateless, read-only│         └──────────┬───────────┘
 │ ┌─────────────────┐ │                    │ writes
 │ │ in-memory geo   │ │                    ▼
 │ │ index (optional)│ │         ┌──────────────────────┐
 │ └─────────────────┘ │         │   Primary DB         │
 └───┬───────────┬─────┘         │ business + geo_index │
     │           │               └──────────┬───────────┘
     │ cache     │ cache miss               │ replication
     ▼           ▼                          ▼
 ┌─────────┐  ┌─────────────────────────────────────────┐
 │  Redis  │  │  Read replicas (business + geo_index)   │
 │ cell →  │  │  replica 1 │ replica 2 │ ... │ replica N │
 │ ids;    │  └─────────────────────────────────────────┘
 │ biz:id →│                    ▲
 │ object  │                    │ nightly / periodic
 └─────────┘          ┌─────────┴──────────┐
     ▲                │ Index builder job  │ rebuilds geo index & cache
     └────────────────│ (batch)            │
                      └────────────────────┘
```

### Flow 1 — Search nearby

1. Client sends `GET /search/nearby?lat&lng&radius=2000`. The [load balancer](../../../basics/06-building-blocks/01-load-balancer.md) picks any LBS instance (they're stateless).
2. LBS maps the radius to a **geohash precision** (2 km → precision 5, see table below) and computes the user's cell plus its **8 neighbours**.
3. For each of the 9 cells, fetch `business_ids` from Redis (`geo:9q8yy` → list); on a miss, read from a replica and fill the cache.
4. Fetch business objects for those IDs (`MGET biz:...` from Redis, falling back to replicas).
5. Compute the **real distance** (haversine formula) to each candidate, drop those outside the radius, apply filters, rank (distance + rating + open now), and paginate.
6. Return ~20 results.

### Flow 2 — Owner updates a business

1. `PUT /businesses/{id}` → Business service → primary DB (updates `business` and, if the location moved, `geo_index`).
2. Invalidate `biz:{id}` in Redis so details are fresh soon.
3. The geo index / cell caches are refreshed by the **periodic job** (requirement F5 says next-day is fine), so searches don't need a synchronous index update.

---

## Deep dives

### 1. Geospatial indexing — the core problem

**Why a normal index fails:** with an index on `lat` and one on `lng`, the query

```sql
SELECT * FROM business
WHERE lat BETWEEN 37.76 AND 37.79
  AND lng BETWEEN -122.43 AND -122.40;
```

can use only one index well. The `lat` range returns a **stripe across the entire globe** at that latitude (millions of rows), and then filters by `lng`. Two 1-D indexes can't efficiently answer a 2-D question.

```
         lng range
            │││
  ──────────┼┼┼──────────  ← lat range = whole horizontal stripe (huge)
  ──────────┼┼┼──────────
            │││          ← lng range = whole vertical stripe (huge)
            │││
   We want only the tiny overlap ▓ — two separate indexes can't give us that cheaply.
```

**The fix:** turn 2-D location into **one key** such that nearby places (usually) get nearby keys. Then ordinary 1-D indexes, caches, and shards work. There are two families:

| Family | Idea | Examples |
|---|---|---|
| **Fixed grid** | Divide the world into cells of fixed sizes at each level | Geohash, S2, H3 |
| **Adaptive tree** | Split an area only where it's dense | Quadtree, R-tree (used by PostGIS) |

#### a) Geohash

**Idea:** repeatedly cut the world in half — longitude, then latitude, alternating — writing `0` for the left/bottom half and `1` for the right/top half. Interleave the bits, then encode every 5 bits as one base-32 character.

```
Step 1: split longitude (-180..180)       Step 2: split latitude (-90..90)
┌──────────┬──────────┐                    ┌──────────┬──────────┐
│          │          │                    │   01     │    11    │
│    0     │    1     │                    ├──────────┼──────────┤
│          │          │                    │   00     │    10    │
└──────────┴──────────┘                    └──────────┴──────────┘
  -180      0       180                    (lng bit, lat bit)

Keep going: each extra bit halves the cell. 5 bits = 1 base-32 character.
San Francisco ≈ "9q8yy..."   — every extra character = a smaller box inside the previous one.
```

**Precision table** (approximate cell size; widely published values):

| Length | Cell size (approx.) | Good for radius |
|---|---|---|
| 4 | 39 km × 19.5 km | 5–20 km |
| 5 | 4.9 km × 4.9 km | 1–2 km (up to ~4.9 km) |
| 6 | 1.2 km × 0.61 km | ≤ 0.5 km |
| 7 | 153 m × 153 m | ~100 m |
| 8 | 38 m × 19 m | tens of metres |

**Why it's great:** a shared prefix means "inside the same box". `9q8yyk` and `9q8yym` are both inside `9q8yy`. Prefix lookups are cheap in any B-tree, sorted set, or key-value store.

**Two gotchas — and the fix for both:**

```
 Problem 1: boundary                         Problem 2: prefix ≠ nearness
 ┌───────────┬───────────┐
 │           │           │                   Points on either side of the equator or
 │        A ●│● B        │                   the prime meridian can be 1 metre apart
 │   9q8yy   │   9q8yz   │                   but share NO prefix at all.
 └───────────┴───────────┘
 A and B are 5 m apart but in different cells.
```

**Fix:** always search the user's cell **plus its 8 neighbours** (neighbours are cheap to compute from the geohash), then filter by real distance.

```
 ┌───────┬───────┬───────┐
 │  NW   │   N   │  NE   │
 ├───────┼───────┼───────┤
 │   W   │ you ● │   E   │     radius ≤ cell size → 9 cells cover the circle
 ├───────┼───────┼───────┤
 │  SW   │   S   │  SE   │
 └───────┴───────┴───────┘
```

**Other cons:** cells are fixed-size, so a precision-6 cell in Manhattan may hold thousands of businesses while one in rural Montana holds none. Also, cells aren't square everywhere and get narrower towards the poles. Under the hood, geohash orders cells along a **Z-order curve**, which sometimes jumps far between consecutive keys.

#### b) Quadtree

**Idea:** start with the whole world as one node. If a node has more than **K** businesses (say 100), split it into 4 children (NW, NE, SW, SE). Repeat. Dense areas get deep, small cells; empty areas stay as big cells.

```
 World (too many) → split into 4
 ┌─────────────────┬─────────────────┐
 │                 │   ┌────┬────┐   │
 │   NW            │   │    │┌┬┐ │   │ ← dense city: split again and again
 │   (few, leaf)   │   ├────┼┼┼┼─┤   │
 │                 │   │    │└┴┘ │   │
 ├─────────────────┼───┴────┴────┴───┤
 │                 │                 │
 │   SW (leaf)     │   SE (leaf)     │
 │                 │                 │
 └─────────────────┴─────────────────┘

 Tree:              root
              ┌──────┼──────┬──────┐
              NW     NE     SW     SE
                ┌───┬─┴─┬───┐
               ...  ...  ... ...   (leaves hold ≤ 100 business IDs)
```

**Search:** walk from the root to the leaf containing the user. If it doesn't have enough results, add neighbouring leaves until you have, say, 20 within the radius.

**Pros:** adapts to density — every leaf has a similar number of businesses, so every query does a similar amount of work. Great for "give me the closest K" rather than "everything within R".

**Cons:**
- It's an **in-memory tree**, not a DB column — each server builds it at startup (minutes for 200M points) and must be updated carefully (tree rebalancing, locking).
- Updating a business's location means removing/re-inserting and possibly splitting/merging nodes.
- Finding neighbours is more involved than with geohash strings.

The ~1.7 GB estimate above means one server holds the whole tree comfortably.

#### c) S2 (Google)

**Idea:** project the Earth onto the **6 faces of a cube**, split each face as a quadtree (up to 30 levels), and number the cells along a **Hilbert curve** to get a 64-bit **cell ID**.

```
  Earth → cube (6 faces) → each face a quadtree → cells numbered along a Hilbert curve

  Z-order (geohash)            Hilbert curve (S2)
  ┌───┬───┐                    ┌───┬───┐
  │ 0 │ 1 │                    │ 1 │ 2 │
  ├───┼───┤   0→1 then jump    ├───┼───┤   0→1→2→3, each step goes to an
  │ 2 │ 3 │   diagonally to 2  │ 0 │ 3 │   ADJACENT cell — no big jumps
  └───┴───┘                    └───┴───┘
```

- The Hilbert curve keeps nearby cells much more often at nearby IDs than geohash's Z-order, so range scans are tighter.
- Cells are much more uniform in area than geohash cells (the cube projection avoids the "squashed near the poles" problem).
- The **region coverer** approximates any shape — a circle, a city boundary, a delivery zone — with a small set of cells of **mixed sizes**. Each becomes one ID range to scan.
- Level 30 cells are about 1 cm²; you pick whatever level matches your radius.

**Cons:** more complex to understand; you need the library (Google's open-source S2 Geometry library, available in several languages).

#### d) H3 (Uber)

**Idea:** cover the Earth with **hexagons** at 16 resolutions (0 = huge, 15 = under 1 m²), built on an icosahedron. Open-sourced by Uber in 2018.

```
    ⬡ ⬡ ⬡
   ⬡ ⬡ ⬡ ⬡       A hexagon has 6 neighbours, all the SAME distance
    ⬡ ⬢ ⬡        from its centre. A square has 4 edge neighbours
   ⬡ ⬡ ⬡ ⬡       + 4 diagonal ones that are ~1.4× farther.
    ⬡ ⬡ ⬡
```

- Uniform neighbours make **"k rings around me"** searches and **smoothing / aggregating** values (demand, prices) over areas clean and even — which is why Uber built it for things like surge pricing and demand forecasting.
- Each parent hexagon has ~7 children, but children don't nest *perfectly* inside their parent (hexagons can't be tiled exactly into smaller hexagons). So it's less suited than S2/geohash for exact "everything inside this cell" prefix queries.
- A few pentagons exist at every resolution (12 per resolution) — a geometric necessity; they're placed in the oceans.

#### Comparison

| | **Geohash** | **Quadtree** | **S2** | **H3** |
|---|---|---|---|---|
| Shape | Rectangles | Rectangles (variable size) | Quadrilateral cells on cube faces | Hexagons (+12 pentagons) |
| Adapts to density? | ❌ Fixed per precision | ✅ Splits dense areas | Partly (mixed levels via coverer) | ❌ Fixed per resolution |
| Key | Base-32 string | Tree node (in memory) | 64-bit cell ID | 64-bit cell ID |
| Fits in a normal DB index? | ✅ Prefix/range scan | ❌ In-memory structure | ✅ ID range scan | ✅ Equality on cell ID |
| Neighbour lookup | Easy (8 neighbours) | Harder (tree walk) | Easy via library | Easiest — `k`-ring |
| Locality | Z-order: some jumps | Good | Hilbert: very good | Good |
| Cell area uniformity | Poor near poles | n/a | Good | Very good |
| Complexity | Low | Medium | High (library) | Medium (library) |
| Typical users | Redis GEO, Elasticsearch, many apps | Classic interview answer, in-memory search | Google Maps, many location DBs | Uber, analytics, mobility apps |

**Recommendation for this design:** **geohash** stored in the DB and cached per cell — simple, fits SQL and Redis, easy to explain. Mention **quadtree** if density variation is the focus ("closest 20 in Manhattan vs Montana"), and **S2/H3** as production-grade alternatives.

### 2. Turning a radius search into cell lookups

```
radius → precision (choose so cell size ≥ radius):
  0.5 km → 6     1 km → 5     2 km → 5     5 km → 4     20 km → 4

search(lat, lng, radius):
  p     = precision_for(radius)
  cells = [geohash(lat, lng, p)] + neighbours(that cell)        # 9 cells
  ids   = union(cache_or_db(cell) for cell in cells)
  biz   = fetch(ids)
  hits  = [b for b in biz if haversine(user, b) <= radius]
  return rank(hits)[:limit]
```

**Not enough results?** (rural areas) Expand: drop one character of precision (cells ×32 bigger) and search again — or widen the radius after asking the user. **Too many?** (downtown, 2 km) Fetch candidates in order of cell distance and stop once you have enough good ones; rank only the top few hundred.

**Ranking:** usually a blend of distance, rating, review count, open-now, and personal relevance. Keep ranking in the LBS so it can change without touching the index.

### 3. Store the index in the DB, in memory, or in Redis?

| Option | Latency | Ops complexity | Freshness |
|---|---|---|---|
| **DB table** `geo_index(geohash, business_id)` on read replicas | ~ms per range scan | Low — just SQL | Good |
| **Redis** `geo:{cell}` → list of IDs ✅ (with DB as source) | Sub-ms | Medium — cache invalidation | Rebuilt periodically |
| **In-memory in each LBS** (quadtree or hash map) | Fastest (no network) | Startup rebuild, memory per server | Rebuilt periodically |

**Recommendation:** source of truth in the DB; per-cell ID lists in Redis; business objects cached by ID. Because the whole index is ~6 GB, any of these is viable — pick the simplest that meets latency.

### 4. Scaling reads: replicate, don't shard (mostly)

[Sharding](../../../basics/04-databases/05-sharding-and-partitioning.md) is tempting ("shard by region"), but:

| Option | Pros | Cons |
|---|---|---|
| **Shard by region/geohash prefix** | Each shard smaller | Hot shards (Manhattan vs Antarctica); searches near region borders hit two shards; resharding is painful |
| **Shard business table by business_id** | Even distribution | A nearby search must hit every shard ❌ |
| **Don't shard the index — replicate it** ✅ | Every replica can answer any query; add replicas for more QPS | Each replica holds the full ~6 GB (fine) |

At ~17k peak QPS with mostly cache hits, a handful of replicas plus Redis is plenty. The **business table** (200 GB) can also stay unsharded with replicas; shard it by `business_id` only if it grows a lot.

**Hot areas** (Times Square, big events): the same cells are queried constantly. That's good for caching — those cell keys stay hot in Redis. If one Redis key gets too hot, replicate it or add a local in-process cache in the LBS ([hot keys](../../../advanced/07-multi-region-and-scale/04-hot-keys-and-hot-partitions.md)).

### 5. Text + location together

"Sushi near me" is both a text query and a geo query.

| Option | How | Trade-off |
|---|---|---|
| Geo first, then filter by category in app | 9 cells → filter `category = sushi` | Simple; fine when categories are a short fixed list |
| **Search engine with geo filter** ✅ for free text | Elasticsearch/OpenSearch: `match "sushi"` + `geo_distance 2km` | Another system to keep in sync (via a change stream from the DB) |
| Cache key per (cell, category) | `geo:9q8yy:sushi` | Many more cache keys |

---

## Scaling, bottlenecks & failures

| What breaks first | Why | Fix |
|---|---|---|
| **DB reads** | 17k QPS of range scans | Redis cell cache; more read replicas |
| **Hot cells** in dense cities | Same key hammered | Cache stays hot; replicate hot keys; local LBS cache |
| **Sparse areas** | 9 cells return nothing | Auto-expand precision/radius |
| **Index rebuild** | Building in-memory quadtree on startup takes minutes | Build offline, load snapshot; roll out servers gradually; keep old ones serving |
| **Stale results** | Index refreshed nightly | Acceptable by requirement; invalidate business object cache on edit |
| **Primary DB down** | Owners can't edit | Searches unaffected (replicas + cache); promote a replica |
| **Redis down** | All reads go to replicas | Replicas sized to survive a cache-miss storm for a while; Redis replicas/cluster |
| **Global users** | Latency from far regions | Deploy LBS + replicas + Redis per region ([geo-replication](../../../advanced/07-multi-region-and-scale/01-geo-replication.md)); route users to nearest region. Data is small, so every region can hold the full dataset |

**Map panning:** clients send many requests while a user drags the map. Debounce on the client, and round coordinates to the cell so repeat requests become cache hits.

---

## Trade-offs summary

| Decision | Chosen | Gave up |
|---|---|---|
| Geo index | Geohash (prefix in DB + Redis) | Density adaptivity (quadtree), uniform cells (S2/H3) |
| Boundary handling | Query 9 cells, filter by real distance | Fetch more candidates than needed |
| Freshness | Periodic index rebuild | Instant visibility of edits |
| Scaling reads | Replicate the full index | Some storage duplication (cheap — it's ~6 GB) |
| Sharding | None for the index | Nothing yet; revisit if data grows 10×+ |
| Storage | SQL for businesses | Easy horizontal write scaling (not needed) |
| Text search | Separate search engine (optional) | One more system to sync |

---

## Interview checklist

- Clarify: radius options? Filters? How fresh must edits be? Global?
- Estimate: ~5–17k QPS search, ~23 writes/s, **geo index ≈ a few GB → fits in memory**.
- Explain **why lat/lng B-tree indexes fail** for 2-D queries.
- Geohash: bit interleaving, base-32, precision ↔ cell size, prefix = containment.
- **Boundary problem** → search 9 cells + haversine filter.
- Quadtree as the density-adaptive alternative; know the build/update cost.
- Mention S2 (Hilbert curve, cube faces, region coverer) and H3 (hexagons, equal neighbours).
- Read-heavy → read replicas + Redis cell cache; **replicate rather than shard** the index.
- Handle sparse areas (expand) and dense areas (rank top-K, hot keys).
- Separate business CRUD (writes) from LBS (reads); stateless LBS behind a load balancer.
