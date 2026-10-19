# Design: Ride Matching

## Brief

**We're building the core of an Uber/Lyft-style app that matches a rider to a nearby available driver within seconds — the core challenge is tracking millions of moving drivers in real time and guaranteeing a driver is never assigned to two riders at once.**

Two very different workloads collide here. Driver location is a firehose: every online driver reports GPS every few seconds, and we only care about the *latest* position. Matching and trips, on the other hand, are low-volume but must be **correct** — double-booking a driver or losing a trip is a real-world failure with money attached.

So the design splits them: an in-memory **geospatial index** for "who's near this point?", and a strongly consistent **trip service** with a state machine and short-lived **driver locks** for assignment.

---

## Requirements

### Functional

- Drivers go online/offline and stream their location.
- Riders request a ride from A to B and see an ETA and price estimate.
- The system finds nearby available drivers and offers the trip to one at a time (driver can accept/decline within ~10 s).
- Trip lifecycle: requested → driver assigned → arriving → in progress → completed (or cancelled).
- Riders see the assigned driver moving on the map.
- **Surge pricing** when demand exceeds supply in an area.

### Non-functional

- Matching latency: a driver offer within a few seconds of request.
- **Strong consistency for assignment**: a driver can't be on two trips; a trip can't have two drivers.
- Location data can be **slightly stale** (seconds) — eventual consistency is fine there.
- High availability; a region outage should not lose in-progress trips.

### Out of scope

- Payments, ratings, fraud detection, routing/map-tile engine internals, pooled rides.

---

## Back-of-the-envelope estimates

Assumptions: **5M drivers online at peak** worldwide, location update **every 4 s**; **20M trips/day**; location message ~100 bytes.

```
Location updates:   5M ÷ 4 s                     = 1.25M updates/s     ← the dominant load
Ingress bandwidth:  1.25M × 100 B                ≈ 125 MB/s

Ride requests:      20M ÷ 86,400                 ≈ 230/s  (peak ~1,000/s, concentrated in cities)

In-memory location index:
   5M drivers × ~100 B (id, lat, lng, status, ts, cell)   ≈ 500 MB   → trivially fits in RAM
   (sharded by region for locality and throughput, not size)

Location history (for trip replay, analytics):
   1.25M/s × 100 B × 86,400                      ≈ 10 TB/day → cheap append store / data lake
```

| Workload | Rate | Consistency need | Storage |
|---|---|---|---|
| Driver locations | ~1.25M/s | Latest-wins, stale OK | In-memory index (Redis/custom) |
| Ride requests / matching | ~1K/s peak | Strong for assignment | Trip DB (SQL / strongly consistent KV) |
| Location history | ~1.25M/s | None (analytics) | Kafka → object storage |

---

## API design

```
Driver app (persistent connection — WebSocket or gRPC stream)
  → location   { driver_id, lat, lng, heading, speed, ts }      every ~4 s
  → status     { online | offline }
  ← offer      { trip_id, pickup, eta, fare_estimate, expires_in: 10 }
  → respond    { trip_id, accept | decline }

Rider app (HTTPS + WebSocket for live updates)
  POST /v1/quotes        { pickup, dropoff }            → { quote_id, price, surge_multiplier, eta }
  POST /v1/trips         { quote_id }  Idempotency-Key  → { trip_id, status: "MATCHING" }
  GET  /v1/trips/{id}                                   → status, driver, live location
  POST /v1/trips/{id}/cancel
  ← trip_update          { trip_id, status, driver_location }
```

The rider's `POST /trips` carries an **idempotency key** — on a flaky mobile network the app will retry, and we must not create two trips. See [Idempotency](../../basics/05-distributed-systems-theory/04-idempotency-retries-timeouts.md).

---

## Data model

```
driver_locations (in-memory, sharded by city/region)
  driver_id → { lat, lng, cell_id, status (available|offered|on_trip|offline), updated_at, vehicle_type }
  cell_id   → set of driver_ids                     -- the geospatial index

trips (PostgreSQL / Spanner-style; strongly consistent)
  trip_id PK, rider_id, driver_id NULL, status, pickup, dropoff, quote_id,
  price, surge_multiplier, created_at, updated_at, version

driver_state (same DB, or strongly consistent KV)
  driver_id PK, current_trip_id NULL, status, lease_expires_at, version

quotes (KV with TTL ~5 min)
  quote_id → { rider_id, price, surge, expires_at }

location_history (Kafka → S3/data lake)
  driver_id, trip_id?, lat, lng, ts
```

**Why split?** Location updates are 1000x more frequent than trip writes and don't need durability — if we lose one, the next arrives in 4 s. Putting them in a SQL DB would melt it. Trips are the opposite: low volume, must never be lost or double-assigned → a transactional database with [ACID](../../basics/04-databases/03-acid-and-transactions.md) guarantees, replicated synchronously within the region.

---

## High-level design

```
 ┌──────────────┐  location every 4s  ┌───────────────────┐       ┌─────────────────────┐
 │  Driver app  │════════════════════►│ Driver Gateway    │──────►│ Kafka "locations"   │──► history
 └──────▲───────┘   (WebSocket)       │ (WebSocket edge)  │       │ (partition by cell) │    / analytics
        │ offer                       └─────────┬─────────┘       └──────────┬──────────┘
        │                                       │ 1. update                  │
        │                                       ▼                            ▼
        │                             ┌───────────────────┐       ┌─────────────────────┐
        │                             │ Location Service  │       │ Surge / supply-     │
        │                             │ geo index (Redis/ │       │ demand aggregator   │
        │                             │ in-memory, by H3) │       │ (stream job)        │
        │                             └─────────▲─────────┘       └──────────┬──────────┘
        │                                       │ 3. nearby available        │ multipliers
        │                                       │    drivers                 ▼
 ┌──────┴───────┐  POST /trips        ┌─────────┴─────────┐       ┌─────────────────────┐
 │  Rider app   │────────────────────►│ Matching Service  │◄──────│  Pricing Service    │
 └──────▲───────┘  2.                 │ (rank by ETA)     │       └─────────────────────┘
        │                             └─────────┬─────────┘
        │ trip updates                          │ 4. lock driver + assign
        │                                       ▼
        │                             ┌───────────────────┐       ┌─────────────────────┐
        └─────────────────────────────│   Trip Service    │──────►│ Trip DB (SQL,       │
                                      │  (state machine)  │       │ strongly consistent)│
                                      └───────────────────┘       └─────────────────────┘
```

**Location flow**

1. Driver app sends a location ping. The gateway forwards it to the Location Service, which computes the cell (e.g. H3 resolution 9 ≈ 0.1 km²) and moves the driver between cell sets if the cell changed. It also publishes to Kafka for history and surge.

**Matching flow**

2. Rider requests a ride with a valid quote. Trip Service creates a trip in `MATCHING` (idempotent on the key).
3. Matching Service asks the Location Service for **available** drivers in the pickup cell and its neighboring rings, expanding outward until it has enough candidates.
4. It ranks candidates by **ETA** (road-network travel time, not straight-line distance), then tries to **lock** the best driver (conditional update, below). If the lock succeeds, it sends the offer.
5. Driver accepts within 10 s → Trip Service moves the trip to `DRIVER_ASSIGNED` and notifies the rider. Decline or timeout → release the lock, try the next candidate.
6. During the trip, the driver's location updates are also forwarded to the rider's socket.

---

## Deep dives

### 1. Handling 1.25M location updates per second

- **Keep it in memory.** Only the latest position matters. Each update is an overwrite, not an insert.
- **Shard by geography.** A city's drivers live on the same shard(s), so a "nearby" query never fans out across the world. Big cities get split across several shards by cell ranges.
- **Persistent connections.** WebSockets or gRPC streams avoid a TCP+TLS handshake per update. See [Real-time Communication](../../basics/01-networking-fundamentals/05-realtime-communication.md).
- **Cheap updates.** If the driver didn't leave their cell, only the coordinates change; the index sets stay the same.
- **Expire silent drivers.** No ping for ~30 s → mark offline, so we never offer a trip to a phone that died.
- **Adaptive frequency.** Idle drivers can report less often; drivers on a trip or near a pickup report more often.

History goes to Kafka and then cheap storage — off the hot path. See [Kafka Internals](../04-event-driven-architecture/01-kafka-internals.md).

### 2. Geospatial indexing: geohash vs quadtree vs H3

The question we keep asking is "which available drivers are within ~2 km of this point?". A B-tree on `(lat, lng)` can only range-scan one dimension well, so we map 2D space to **cells**.

| | **Geohash** | **Quadtree** | **H3 (hexagons)** |
|---|---|---|---|
| Idea | Interleave lat/lng bits → base32 string; shared prefix ≈ nearby | Recursively split a square into 4 when it has too many points | Earth tiled with hexagons at 16 resolutions |
| Cell shape | Rectangles | Squares of varying size | Hexagons (+ a few pentagons) |
| Adapts to density | No (fixed precision) | Yes — dense downtown gets small cells | No, but you pick resolution per use |
| Neighbors | 8 neighbors; edge cases at boundaries where prefixes differ | Tree walk | All 6 neighbors equidistant — clean "k-ring" queries |
| Storage | Easy — a string key, works in Redis (`GEOSEARCH`) or any DB | In-memory tree, rebuild/rebalance needed | 64-bit integer cell ID; easy to key on |
| Used by | Redis GEO, many DBs | Classic interview answer, some map services | Uber (open-sourced it) |

```
Geohash: nearby points share a prefix          H3 k-ring around the pickup cell
  "tdr1y" ⊂ "tdr1" ⊂ "tdr"                          ⬡ ⬡ ⬡
  query: pickup cell + 8 neighbours              ⬡ ⬡ ⬡ ⬡     ring 1 = 6 cells
  (needed because a point near a cell edge        ⬡ ⬡ ● ⬡ ⬡   ring 2 = 12 more
   is close to points in other cells)              ⬡ ⬡ ⬡ ⬡
                                                    ⬡ ⬡ ⬡
```

A solid answer: **H3 (or geohash) cells as keys in an in-memory store**, search the pickup cell plus expanding rings until you have ~10–20 candidates, then compute real ETAs for just those. Hexagons are nice because every neighbor is the same distance away, which also makes surge and supply/demand heatmaps cleaner.

### 3. Trip state machine

Every trip moves through explicit states, and every transition is a **conditional write** on the current state (and a `version` column), so two concurrent events can't both win.

```
            request
               │
               ▼
          ┌──────────┐  no driver found / timeout   ┌───────────┐
          │ MATCHING │─────────────────────────────►│ NO_DRIVERS│
          └────┬─────┘                              └───────────┘
               │ driver accepts
               ▼
      ┌──────────────────┐   rider/driver cancels   ┌───────────┐
      │ DRIVER_ASSIGNED  │─────────────────────────►│ CANCELLED │
      └────────┬─────────┘                          └───────────┘
               │ driver at pickup                         ▲
               ▼                                          │
          ┌──────────┐ ───────────────────────────────────┘
          │ ARRIVED  │
          └────┬─────┘
               │ trip starts
               ▼
        ┌─────────────┐   trip ends    ┌───────────┐
        │ IN_PROGRESS │───────────────►│ COMPLETED │ ──► payment, receipts (async)
        └─────────────┘                └───────────┘
```

```sql
UPDATE trips SET status = 'IN_PROGRESS', version = version + 1
WHERE trip_id = :id AND status = 'ARRIVED' AND version = :v;
-- 0 rows updated → someone else changed it; re-read and decide
```

State-change events are published (via a [Transactional Outbox](../02-distributed-transactions/03-transactional-outbox.md)) to payments, notifications, and analytics. Billing after completion is a multi-service flow — a [Saga](../02-distributed-transactions/02-saga-pattern.md), not a distributed transaction.

### 4. Consistent driver assignment: locks and leases

The race: two riders' matchers pick the same nearby driver at the same moment. Both send offers; the driver accepts one, the other rider waits forever — or worse, both trips get the driver.

Fix: **before sending an offer, atomically claim the driver with a lease.**

```sql
UPDATE driver_state
SET status = 'OFFERED', current_trip_id = :trip, lease_expires_at = now() + interval '15 seconds'
WHERE driver_id = :d
  AND (status = 'AVAILABLE' OR (status = 'OFFERED' AND lease_expires_at < now()));
-- 1 row → we own the driver for 15 s, send the offer
-- 0 rows → someone else has them, try the next candidate
```

- The **lease** (an expiring lock) means a crashed matcher can't hold a driver forever — after 15 s the claim lapses automatically.
- On accept, the Trip Service, in **one transaction**, sets the trip to `DRIVER_ASSIGNED` and the driver to `ON_TRIP`, checking the driver's `current_trip_id` still equals this trip. A late accept after lease expiry is rejected.
- The same thing can be done with Redis `SET driver:{id}:lock trip NX PX 15000`, but then the final assignment must still be checked against the database (use the lock value / a **fencing token**, as explained in [Distributed Locks](../01-consensus-and-coordination/04-distributed-locks.md)).

The in-memory location index might still show the driver as "available" for a moment — that's fine, because the **database claim is the source of truth**; the index is only for finding candidates.

**Surge (high level).** A stream job ([Stream Processing](../04-event-driven-architecture/04-stream-processing.md)) counts open requests and available drivers per H3 cell over a sliding window (e.g. 1–2 minutes). When demand/supply crosses thresholds, the cell's multiplier rises (smoothed across neighboring cells to avoid sharp borders). The Pricing Service reads the multiplier when creating a quote, and the **quote locks the price** for a few minutes so the rider pays what they saw.

---

## Bottlenecks and trade-offs

| Problem | Fix | Trade-off |
|---|---|---|
| 1.25M location writes/s | In-memory, geo-sharded index; latest-wins | Lose positions on a crash (refilled within seconds) |
| Hot downtown cells / big events | Finer cells, split hot shards. See [Hot Keys](../07-multi-region-and-scale/04-hot-keys-and-hot-partitions.md) | More neighbor cells to query |
| Straight-line distance ≠ drive time | Rank top candidates by routing-engine ETA | Extra latency/compute per match |
| Double-assigning a driver | Conditional claim with lease in strongly consistent store | Matching throughput bounded by DB writes (fine at ~1K/s per region) |
| Matcher crashes mid-offer | Lease expiry frees the driver | Driver idle for up to the lease time |
| Duplicate trip on rider retry | Idempotency key on `POST /trips` | Must store keys briefly |
| Region outage | Trips replicated to standby region; drivers reconnect there. See [Active-Active vs Active-Passive](../07-multi-region-and-scale/02-active-active-vs-active-passive.md) | Failover takes seconds; some in-flight offers lost |
| Surge flapping | Sliding windows + smoothing across neighbours | Slower reaction to real spikes |

---

## Interview tips

- Split the problem out loud: **high-volume, stale-OK locations** vs **low-volume, must-be-correct trips**. This is the main insight.
- Know at least one geo index well (geohash or H3) and why you query **neighbor cells**.
- Interviewers will ask "how do you stop two riders getting the same driver?" — answer with a **conditional update + lease**, not "we use a lock" vaguely.
- Draw the **trip state machine** and make transitions conditional on the current state.
- Common mistakes: storing every location ping in SQL, matching by straight-line distance only, forgetting driver timeouts/declines, global (not per-city) sharding.
- Mention that surge is computed per cell from a stream job and **locked into the quote**.
