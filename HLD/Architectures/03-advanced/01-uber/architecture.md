# Uber (Ride-Hailing) — Architecture

## Brief

**A ride-hailing system connects a rider who wants a trip with a nearby available driver in seconds, tracks the car live on a map, prices the trip (including surge), and charges the rider at the end.**

Under the hood it's three very different systems glued together:
- A **real-time location system** — millions of drivers sending GPS every few seconds, indexed so "drivers near this point" is instant.
- A **matching / dispatch system** — pick the best driver, offer the ride, make sure one driver never gets two riders.
- A **transactional system** — trips and payments, where correctness matters more than speed.

The design is mostly about treating each of these with the right consistency level: **location can be a few seconds stale; trip state and money cannot.**

---

## The analogy that makes it click

**Uber is a taxi dispatch office with a giant wall map — run by computers, for a whole city at once.**

- Every taxi radios in its position every few seconds, and a clerk moves its pin on the wall map (**location updates → in-memory geo index**). Old positions are just overwritten.
- A customer calls. The dispatcher looks at the pins **in that neighbourhood** (**geospatial query**), picks the taxi that can get there fastest (**matching by ETA**), and radios: "Pickup at 5th and Main, take it?" (**offer**).
- The driver has 15 seconds to say yes. If not, the dispatcher tries the next one (**offer timeout**).
- The moment a driver says yes, their pin gets a red flag so no other dispatcher can give them a second job (**lock / atomic state change**).
- The ride details go into the official logbook in ink (**trip DB, ACID**), and at the end the cashier charges the customer (**payment**).
- When it's raining and every customer is calling but few taxis are free, the office raises prices for that neighbourhood (**surge pricing**), which brings more drivers in and calms demand.

---

## Requirements

### Functional

| # | Requirement |
|---|---|
| F1 | **Drivers** go online/offline and send their location every few seconds |
| F2 | **Riders** see nearby available cars on the map before requesting |
| F3 | Rider enters pickup + destination and gets an **ETA and upfront fare** (including surge) |
| F4 | Rider requests a ride → system **matches** a driver; driver can accept or decline |
| F5 | **Trip lifecycle:** driver en route → arrived → trip in progress → completed (or cancelled) |
| F6 | **Live tracking:** rider sees the driver moving; both see ETA |
| F7 | **Payment** charged automatically at trip end; driver earnings recorded |
| F8 | Ratings, trip history, receipts |

Out of scope (mention only): pooling/shared rides, scheduled rides, food delivery, driver onboarding, fraud detection, in-app chat.

### Non-functional

| Property | Target |
|---|---|
| **Matching latency** | Driver found / offered within a few seconds of a request |
| **Location freshness** | Driver positions at most ~5 s old; drops of a few updates are fine |
| **Consistency** | **Strong** for trip state and payments (one driver ↔ one trip; never charge twice). **Eventual** for location and the "nearby cars" map |
| **Availability** | Very high for requesting and completing rides — an outage strands people |
| **Scale** | Millions of concurrent drivers globally; extreme local spikes (concerts, airports, New Year's Eve) |
| **Durability** | Trips and payments must never be lost |

See [CAP theorem](../../../basics/05-distributed-systems-theory/01-cap-theorem.md) and [consistency models](../../../basics/05-distributed-systems-theory/02-consistency-models.md): different parts of this system deliberately sit on different sides.

---

## Back-of-the-envelope estimation

**Assumptions** (round numbers for the interview, not Uber's real figures):
- **1 million drivers online** at global peak
- Each online driver sends a location update **every 4 seconds**
- **20 million trips per day**
- Riders with the app open poll/receive "nearby cars" every ~5 s; assume **250k riders** looking at the map at peak
- Location update message ≈ **100 bytes** (driver id, lat, lng, heading, speed, timestamp, status)
- Trip record ≈ **2 KB** (plus the route stored separately)

**Location updates (the dominant write load)**

```
1,000,000 drivers / 4 s = 250,000 updates/sec
Bandwidth in: 250,000 × 100 B = 25 MB/s ≈ 200 Mbps
```

Small per message, but 250k writes/sec is far too many for a typical disk-based SQL database to absorb as updates → it has to be in memory.

**Nearby-driver queries**

```
250,000 riders / 5 s = 50,000 geo queries/sec at peak
```

**Trip requests**

```
20M trips / 86,400 s ≈ 230 trips/sec average
Peak (×3–5 at rush hour, events) ≈ 1,000 trips/sec
Each request may send 1–3 offers before acceptance → a few thousand matching operations/sec
```

**Live tracking pushes**

```
Trips in progress at peak: say ~30% of online drivers ≈ 300,000
Push the driver's location to the rider every ~4 s → 75,000 pushes/sec
```

**Storage**

```
Trips: 20M × 2 KB = 40 GB/day ≈ 15 TB/year
Location history (for routes, disputes, analytics, ML):
  250,000/s × 100 B × 86,400 s ≈ 2.2 TB/day  → compressed to cold storage
Current location index: 1M drivers × ~100 B = 100 MB  (tiny — fits in RAM many times over)
```

**Takeaways:**
- The **live location index is small but extremely write-hot** → in-memory, partitioned by geography.
- The **trip store is modest in size but must be correct** → a transactional DB, sharded by city/region.
- **Location history is big but cold** → stream it to cheap storage.

---

## API design

Two apps, two traffic types: normal request/response calls over HTTPS through an [API gateway](../../../basics/06-building-blocks/02-reverse-proxy-and-api-gateway.md), and a persistent **WebSocket** per active app for streaming location and pushing events ([real-time communication](../../../basics/01-networking-fundamentals/05-realtime-communication.md)).

### Driver app

```
# Go online / offline
POST /v1/drivers/me/status
{ "status": "online", "vehicle_type": "uberX" }

# Location stream (WebSocket message, every ~4 s)
→ { "type": "loc", "lat": 37.7764, "lng": -122.4172, "heading": 92, "speed_mps": 8.1,
    "ts": 1792500000123, "seq": 5521 }

# Ride offer pushed to driver (WebSocket)
← { "type": "offer", "offer_id": "of_77", "trip_id": "t_9001",
    "pickup": {"lat": 37.779, "lng": -122.414}, "pickup_eta_s": 240, "expires_in_s": 15 }

# Accept / decline (idempotent on offer_id)
POST /v1/offers/of_77/accept
POST /v1/offers/of_77/decline

# Trip progress
POST /v1/trips/t_9001/arrived
POST /v1/trips/t_9001/start
POST /v1/trips/t_9001/complete     { "end_lat": ..., "end_lng": ..., "odometer_m": 6120 }
```

### Rider app

```
# Fare estimate (returns a quote that's valid for a short time)
POST /v1/fare-estimates
{ "pickup": {"lat": 37.7764, "lng": -122.4172},
  "dropoff": {"lat": 37.7952, "lng": -122.3936},
  "vehicle_type": "uberX" }
→ { "quote_id": "q_31", "fare": {"amount": 1840, "currency": "USD"},
    "surge_multiplier": 1.4, "pickup_eta_s": 300, "expires_at": "2026-10-20T10:17:00Z" }

# Request a ride — Idempotency-Key header so a retry doesn't create two trips
POST /v1/trips
Idempotency-Key: 6f1c2a9e-...
{ "quote_id": "q_31", "payment_method_id": "pm_12" }
→ 202 Accepted { "trip_id": "t_9001", "status": "MATCHING" }

# Cancel
POST /v1/trips/t_9001/cancel

# Pushed to rider over WebSocket
← { "type": "trip_update", "trip_id": "t_9001", "status": "DRIVER_ASSIGNED",
    "driver": {"name": "Ravi", "car": "Toyota Prius", "plate": "8ABC123"}, "eta_s": 240 }
← { "type": "driver_loc", "trip_id": "t_9001", "lat": ..., "lng": ..., "eta_s": 180 }

# Nearby cars on the map (before requesting)
GET /v1/drivers/nearby?lat=37.7764&lng=-122.4172&vehicle_type=uberX
→ { "drivers": [ {"id_hash": "d1x", "lat": ..., "lng": ..., "heading": 90}, ... ] }
```

Note `id_hash`: the nearby-cars map doesn't expose real driver IDs or exact identities, and positions may be slightly fuzzed for privacy.

---

## Data model

| Data | Store | Key / partitioning | Why |
|---|---|---|---|
| **Current driver location + status** | In-memory store (Redis or a custom in-memory service) — see [caching](../../../basics/06-building-blocks/03-caching.md) | Partitioned by **city / geo cell** | 250k writes/s, only the latest value matters, OK to lose briefly |
| **Driver state** (`OFFLINE`, `AVAILABLE`, `OFFERED`, `ON_TRIP`) | Same in-memory store, plus durable copy in Driver DB | `driver_id` | Needs atomic compare-and-set during matching |
| **Trips** | Relational / NewSQL DB with [ACID transactions](../../../basics/04-databases/03-acid-and-transactions.md) | [Sharded](../../../basics/04-databases/05-sharding-and-partitioning.md) by city/region (or `trip_id` with city in the key) | State machine must be correct; joins with payments |
| **Payments / ledger** | Relational DB, append-only ledger | `trip_id`, `account_id` | Money: strong consistency, audit trail |
| **Location history** | Kafka → wide-column store (Cassandra) / object storage | `(driver_id, day)` | Huge, append-only, rarely read |
| **Surge multipliers** | In-memory cache | `city:h3_cell` | Read on every fare estimate; recomputed every ~minute |
| **Users, drivers, vehicles** | Relational DB + cache | `user_id`, `driver_id` | Classic profile data |

### Trip table

```
trips
──────────────────────────────────────────────────
trip_id            BIGINT PK  (globally unique, time-ordered)
city_id            INT        (shard key component)
rider_id           BIGINT
driver_id          BIGINT NULL
status             ENUM(REQUESTED, MATCHING, DRIVER_ASSIGNED, DRIVER_ARRIVED,
                        IN_PROGRESS, COMPLETED, CANCELLED, NO_DRIVERS)
quote_id           TEXT       (locked fare + surge)
pickup_lat/lng, dropoff_lat/lng
requested_at, accepted_at, started_at, completed_at
fare_amount, currency
payment_status     ENUM(AUTHORIZED, CAPTURED, FAILED, REFUNDED)
version            INT        (optimistic concurrency)
```

### Live location (in memory)

```
driver:{id}            → { lat, lng, heading, status, vehicle_type, cell, ts }   TTL 30 s
cell:{city}:{h3_cell}  → set of available driver_ids in that cell
```

A TTL on the driver entry means a driver whose app died silently **disappears from matching** after ~30 s, without anyone needing to clean up.

---

## High-level architecture

```
   ┌────────────┐                                  ┌────────────┐
   │ Rider app  │                                  │ Driver app │
   └─────┬──────┘                                  └─────┬──────┘
         │ HTTPS (requests)  + WebSocket (push)          │ WebSocket (loc stream) + HTTPS
         ▼                                               ▼
 ┌──────────────────────────────────────────────────────────────────┐
 │        Load balancer (L4 for WebSockets) + API gateway           │
 │        auth, rate limiting, routing                              │
 └───────┬───────────────────────────┬─────────────────────┬────────┘
         │ REST                      │                     │
         ▼                           ▼                     ▼
 ┌───────────────┐       ┌─────────────────────────┐   ┌───────────────┐
 │ Trip service  │       │ WebSocket gateway fleet │   │ Pricing / ETA │
 │ (state machine│       │ (stateful: holds conns) │   │ service       │
 │  + outbox)    │       └───┬───────────────▲─────┘   │ (maps, routing│
 └──┬─────┬──────┘           │ loc updates   │ pushes  │  surge lookup)│
    │     │                  ▼               │         └──────▲────────┘
    │     │          ┌────────────────┐      │                │
    │     │          │ Location       │      │                │ surge per cell
    │     │          │ service        │──────┼────────────┐   │
    │     │          └───┬────────┬───┘      │            │   │
    │     │   current    │        │ publish  │            │   │
    │     │   position   ▼        ▼          │            │   │
    │     │   ┌─────────────────┐ ┌────────────────────────────────────┐
    │     │   │ Geo index       │ │            Kafka                   │
    │     │   │ (in-memory,     │ │ driver-locations │ trip-events │ ... │
    │     │   │  per city/cell) │ └──┬──────────────┬─────────────┬────┘
    │     │   └───────▲─────────┘    │              │             │
    │     │           │ nearby query  ▼              ▼             ▼
    │     │           │       ┌─────────────┐ ┌─────────────┐ ┌──────────────┐
    │     │  ┌────────┴─────┐ │ Surge stream│ │ Location    │ │ Notification │
    │     └─►│ Matching /   │ │ processor   │ │ history     │ │ service      │
    │        │ Dispatch     │ │ (supply vs  │ │ (Cassandra/ │ │ (push, SMS)  │
    │        │ service      │ │  demand per │ │  S3)        │ └──────────────┘
    │        └──────┬───────┘ │  cell)      │ └─────────────┘
    │               │         └─────────────┘
    │               │ CAS driver AVAILABLE → OFFERED → ON_TRIP
    ▼               ▼
 ┌───────────────────────┐        ┌──────────────────┐      ┌──────────────────┐
 │ Trip DB (sharded by   │───────►│ Payment service  │─────►│ Payment provider │
 │ city, replicated)     │ events │ + ledger DB      │      │ (Stripe, Adyen..)│
 └───────────────────────┘        └──────────────────┘      └──────────────────┘
```

The system is split into services by responsibility ([monolith vs microservices](../../../advanced/05-microservices-patterns/01-monolith-vs-microservices.md)); they find each other through [service discovery](../../../advanced/05-microservices-patterns/02-service-discovery.md).

### Flow 1 — Driver location update

1. Driver app sends `{lat, lng, ts, seq}` every ~4 s over its WebSocket to a gateway node.
2. The gateway forwards it to the **Location service** (routed by city so the right partition gets it).
3. Location service drops out-of-order or obviously wrong points (old `seq`, impossible speed jumps), computes the driver's **H3 cell**, and updates the in-memory geo index: `driver:{id}` and, if the cell changed, moves the driver between `cell:` sets.
4. It also publishes the event to Kafka `driver-locations` (partitioned by `driver_id`) for history, surge, and — if the driver is on a trip — pushing to that trip's rider.

### Flow 2 — Rider sees nearby cars

1. Rider app asks `GET /drivers/nearby` (or gets it pushed every few seconds).
2. Location service computes the rider's cell and a ring of neighbouring cells, reads the `cell:` sets, returns a handful of available cars. Eventual consistency is fine — the map is decorative.

### Flow 3 — Request → match → accept

1. Rider gets a fare estimate → **quote** (price + surge locked for a few minutes).
2. `POST /trips` with an **Idempotency-Key** → Trip service creates the trip in `MATCHING` state (one DB transaction) and emits `trip.requested` via the outbox.
3. **Matching service** asks the geo index for available drivers in nearby cells, gets ETAs from the routing/ETA service, and ranks candidates.
4. It **atomically** flips the best driver `AVAILABLE → OFFERED(trip_id)` (compare-and-set). If that fails, someone else got them — try the next.
5. Sends the offer to the driver's WebSocket. The driver has ~15 s.
6. **Accept** → Trip service does a conditional update `MATCHING → DRIVER_ASSIGNED, driver_id = X` and the driver state becomes `ON_TRIP`. Rider is notified.
7. **Decline / timeout** → driver back to `AVAILABLE`, matching tries the next candidate (possibly widening the search). After N tries or T seconds → `NO_DRIVERS`, rider told to try again.

### Flow 4 — Trip in progress

1. Driver taps **Arrived** → **Start** → **Complete**; each is a state transition in the Trip service.
2. During the trip, the driver's location events (from Kafka) are routed to the WebSocket gateway node holding the **rider's** connection and pushed to the rider with an updated ETA.
3. The route (sequence of points) is recorded in location history for fare calculation and disputes.

### Flow 5 — Trip completes → payment

1. `complete` → Trip service computes the final fare (from the quote, or time + distance if the route changed a lot) and moves to `COMPLETED` in one transaction that also writes an outbox event `trip.completed`.
2. Payment service consumes it and **captures** the payment (pre-authorised at request time) using `trip_id` as the idempotency key.
3. Ledger entries: rider charged, platform fee, driver earnings. Driver payouts are batched later.
4. Receipt + rating prompts are sent by the Notification service.

---

## Deep dives

### 1. Location ingestion and the geospatial index

**The problem:** 250k location writes/sec and 50k+ "who's near here?" queries/sec, over data that changes every few seconds.

**Geospatial indexing recap.** A normal database index can't answer "near this point" efficiently, so we turn `(lat, lng)` into a **cell ID** and index by cell. The options:

| Index | One-line idea | Fit for Uber |
|---|---|---|
| **Geohash** | Interleave lat/lng bits → base-32 string; shared prefix = same box | Simple, but fixed square-ish cells and edge effects |
| **Quadtree** | Split dense areas into 4 recursively | Adapts to density, but **re-balancing under 250k moves/s** is painful |
| **S2** | Cube faces + Hilbert curve → 64-bit cell IDs | Good locality, flexible coverings |
| **H3** | Hexagonal cells at 16 resolutions; every neighbour is equidistant | ✅ Built by Uber for exactly this: neighbour rings and per-area aggregation (surge, demand) |

For the full explanation with diagrams, see [Proximity service — geospatial indexing](../../02-intermediate/07-proximity-service/architecture.md).

**Why a fixed grid (geohash/S2/H3) beats a quadtree here:** with a fixed grid, a driver moving is just **"remove from cell A's set, add to cell B's set"** — O(1), no tree rebalancing. A quadtree is great for mostly-static data (restaurants) but awkward when every point moves every few seconds.

**Search:** "available drivers within ~2 km" = take the rider's H3 cell, expand to `k` rings of neighbours (`k-ring`), union the driver sets, then compute real ETAs for the closest few dozen.

```
        ⬡ ⬡ ⬡
       ⬡ ⬡ ⬡ ⬡          k = 0: rider's own cell
      ⬡ ⬡ ⬢ ⬡ ⬡         k = 1: + 6 neighbours
       ⬡ ⬡ ⬡ ⬡          k = 2: + 12 more ...
        ⬡ ⬡ ⬡           expand k until enough candidates
```

**Where does the index live?**

| Option | Write capacity | Query speed | Durability | Verdict |
|---|---|---|---|---|
| SQL DB with spatial index | ❌ 250k updates/s of the same rows → lock/IO bound | OK | ✅ | Wrong tool |
| Cassandra / KV on disk | High writes | Geo query needs cell lookups + read-repair | ✅ | Workable for history, slow for live |
| **In-memory (Redis / custom service), partitioned by city & cell** ✅ | Very high | Sub-ms | ❌ but rebuilt from the next update within ~4 s | Best fit |

Losing the in-memory index isn't a disaster: **every driver re-reports within seconds**, so it self-heals. That's what makes "memory only" acceptable.

**Partitioning the index:**

| Option | Pros | Cons |
|---|---|---|
| By `driver_id` ([consistent hashing](../../../basics/05-distributed-systems-theory/03-consistent-hashing.md)) | Even load | A nearby query must ask **every** partition ❌ |
| **By geography (city → cells)** ✅ | A nearby query hits 1 partition (2 at borders) | Hot spots: Manhattan ≫ rural Kansas; airports at peak |

Partition by geography, but **not equal-sized areas** — size partitions by load. A dense city gets split into several partitions by cell ranges; a sparse region shares one. Uber has publicly described using consistent hashing with gossip-based membership (its open-source Ringpop library) to spread this kind of work across nodes; any consistent-hashing scheme works for the interview.

**Hot areas** (stadium after a concert, airport queues): many riders and drivers in a few cells → one partition overheats. Fixes: split that city's partition further, replicate reads of hot cells, and throttle "nearby cars" refresh for riders in that area. See [hot keys & hot partitions](../../../advanced/07-multi-region-and-scale/04-hot-keys-and-hot-partitions.md).

**Reducing update volume:** send updates less often when the driver is stationary or offline-ish, and more often during a trip (dynamic interval). Small savings × 1M drivers add up.

### 2. Matching (dispatch)

**Which driver?**

| Strategy | How | Pros | Cons |
|---|---|---|---|
| Nearest by straight-line distance | Closest point in geo index | Trivial | A driver 300 m away across a river/highway may be 10 min away |
| **Nearest by ETA** ✅ | Take the ~10–20 closest by distance, compute road ETA for each, pick lowest | Much better pickups | Needs a fast routing/ETA service |
| **Batched matching** ✅ at scale | Collect requests for a short window (e.g. a couple of seconds) per area, then solve an assignment problem across all requests and drivers | Better global outcome — fewer total minutes of empty driving | Adds a small delay; more complex |

```
Pickup ETAs (minutes):        D1    D2
                       R1      2     3
                       R2      3    12

Greedy, R1 first:  R1 → D1 (2 min), then R2 → D2 (12 min)   total = 14 min
Batched:           R1 → D2 (3 min),      R2 → D1 (3 min)    total =  6 min
```

Ride-hailing platforms commonly use batching for this reason. In an interview: start greedy-by-ETA, then mention batching as the improvement.

Other ranking factors: driver heading (already pointing towards the rider), vehicle type, driver finishing a trip nearby soon, fairness across drivers, acceptance likelihood.

**The offer flow:** offer one driver at a time with a timeout (sending to several at once and taking the first "yes" is faster but annoys drivers whose "yes" is rejected).

```
 MATCHING ──► offer D1 ──(15 s timeout / decline)──► offer D2 ──(accept)──► DRIVER_ASSIGNED
                │                                        │
         D1: AVAILABLE→OFFERED→AVAILABLE           D2: AVAILABLE→OFFERED→ON_TRIP
```

**Never assign one driver to two riders.** Two matching workers (handling two nearby riders) may both pick driver D at the same moment.

| Option | How | Trade-off |
|---|---|---|
| [Distributed lock](../../../advanced/01-consensus-and-coordination/04-distributed-locks.md) on `driver:D` | Acquire lock with TTL, offer, release | Works; lock service in the hot path; must handle lock expiry |
| **Atomic compare-and-set on driver state** ✅ | `SET driver:D:state OFFERED:t_9001 only if current == AVAILABLE` (Redis Lua / `WATCH`, or a conditional DB update) | One round trip; the state itself is the lock |
| Single owner per area | All matching for a cell partition runs on one node, sequentially | No contention by design; that node is a hotspot and needs failover |

**Recommendation:** route matching for an area to the partition that owns it (cuts contention), **and** use compare-and-set on driver state as the safety net. The final source of truth is the **trip DB's conditional update**:

```sql
UPDATE trips
SET status = 'DRIVER_ASSIGNED', driver_id = :d, version = version + 1
WHERE trip_id = :t AND status = 'MATCHING';      -- 0 rows updated → already taken/cancelled
```

**Idempotency:** the driver's "accept" may be retried on a flaky network. `accept(offer_id)` is idempotent — a second accept for the same offer returns the same result instead of erroring or re-running side effects ([idempotency, retries & timeouts](../../../basics/05-distributed-systems-theory/04-idempotency-retries-timeouts.md)).

### 3. Trip lifecycle: a strict state machine

```
 REQUESTED ─► MATCHING ─┬─► DRIVER_ASSIGNED ─► DRIVER_ARRIVED ─► IN_PROGRESS ─► COMPLETED
                        │          │                  │
                        │          └──── cancel ──────┴──► CANCELLED (fee rules apply)
                        ├─► NO_DRIVERS
                        └─► CANCELLED (by rider)
```

- **Every transition is a conditional update** (`WHERE status = <expected>`), so out-of-order or duplicate events can't move the trip backwards (e.g. a late "arrived" after "completed").
- The trip DB is the **source of truth**; the in-memory driver state is a fast copy that can be repaired from it.
- **Publishing events reliably:** "update trip row" and "publish `trip.completed` to Kafka" must not drift apart (DB updated but event lost → driver never paid). Use the [transactional outbox](../../../advanced/02-distributed-transactions/03-transactional-outbox.md): write the event to an `outbox` table in the **same transaction**, and a relay publishes it to [Kafka](../../../advanced/04-event-driven-architecture/01-kafka-internals.md).
- **Storage choice:** a relational DB (or a distributed SQL database) [sharded](../../../basics/04-databases/05-sharding-and-partitioning.md) by city — almost every query is "trips in this city right now" or "this trip by ID" — with synchronous [replicas](../../../basics/04-databases/04-replication.md) so committed trips survive a node loss.

**Timers:** offers expire, drivers waiting at pickup start charging a wait fee after N minutes, trips stuck in `MATCHING` too long are cancelled. Use a durable timer/scheduler (delayed messages on a [queue](../../../basics/06-building-blocks/05-message-queues.md), or a timer table scanned regularly) rather than in-memory sleeps that vanish on restart.

### 4. Surge pricing

**Goal:** when demand outstrips supply in an area, raise prices — fewer marginal requests, more drivers drawn in — so riders who need a car can still get one.

**Inputs per H3 cell, per short window (e.g. 1–2 min):**
- **Demand:** ride requests, fare estimates (people checking prices), app opens.
- **Supply:** available drivers in the cell (from the location stream).

```
 driver-locations ──┐
                    ├──► Stream processor ──► per (cell, 1-min window):
 trip-requests  ────┤     (Flink / Kafka         supply = 12 available
 fare-estimates ────┘      Streams)               demand = 40 requests
                                                   ratio  = 3.3
                                                      │
                                                      ▼
                                           multiplier = f(ratio), smoothed
                                           across neighbouring cells & time
                                                      │
                                                      ▼
                                       Surge cache: city:cell → 1.6×  (TTL ~2 min)
                                                      │
                                       Pricing service reads on every fare estimate
```

This is classic windowed aggregation — see [stream processing](../../../advanced/04-event-driven-architecture/04-stream-processing.md).

| Concern | Approach |
|---|---|
| **Jumpy prices** | Smooth over time (moving average) and across neighbouring cells (H3 rings make this even) |
| **Cell too small / too few events** | Aggregate at a coarser resolution, or blend with parent cell |
| **Rider sees one price, pays another** | The **quote** locks fare + multiplier for a few minutes; the trip references `quote_id` |
| **Stream processor down** | Fall back to last known multipliers, decaying towards 1.0× — never block requests on surge |
| **Fairness / regulation** | Caps per market, disabled during emergencies (policy, not tech) |

### 5. Payments: pre-authorise, capture, and pay out (a saga)

Booking a trip touches several services that each own their data, so a single ACID transaction across all of them isn't possible. Use a [saga](../../../advanced/02-distributed-transactions/02-saga-pattern.md): a sequence of local steps, each with a compensating action.

```
 Step                              Compensation if a later step fails
 ─────────────────────────────────────────────────────────────────────
 1. Trip REQUESTED                 → cancel trip
 2. Pre-authorise rider's card     → void the authorisation
    (hold estimated fare)
 3. Match driver
 ... trip happens ...
 4. Trip COMPLETED (final fare)
 5. Capture payment                → retry; if card fails → mark debt,
                                     try backup card, restrict account
 6. Write ledger: rider debit,     → reversing ledger entries (never delete)
    platform fee, driver credit
 7. Driver payout (batched daily/weekly, or instant on request)
```

Rules that matter:
- **Idempotency keys** on every call to the payment provider (e.g. `capture:{trip_id}`). A retried capture after a timeout must not charge twice.
- **Ledger is append-only** — corrections are new entries, not edits. Totals are derived.
- **Don't block the ride on payments.** If the payment service is slow, the driver can still end the trip; capture happens asynchronously from the `trip.completed` event. A [circuit breaker](../../../advanced/05-microservices-patterns/03-circuit-breaker-and-bulkhead.md) around the payment provider keeps a slow provider from tying up Trip service threads, and bulkheads keep payment traffic from starving matching.
- **Strong consistency** for the ledger: a relational DB with [ACID transactions](../../../basics/04-databases/03-acid-and-transactions.md).

### 6. Real-time connections: the WebSocket gateway

WebSocket servers hold open connections, which makes them [stateful](../../../basics/02-client-server-and-apis/03-stateless-vs-stateful.md): a push for rider R must reach **the specific node** holding R's connection.

```
 Kafka: driver-locations (trip t_9001)
        │
        ▼
 Push router ── looks up "rider R → gateway node 17" in a connection registry (Redis)
        │
        ▼
 Gateway node 17 ── WebSocket ──► Rider R's phone
```

| Concern | Approach |
|---|---|
| Routing pushes | Connection registry `user_id → gateway node`, updated on connect/disconnect (with TTL heartbeat) |
| [Load balancing](../../../basics/06-building-blocks/01-load-balancer.md) long-lived connections | L4 balancer; balance by connection count, not request count; drain nodes gracefully on deploy |
| Gateway node dies | Clients reconnect (with jittered backoff) to another node; registry updated; missed trip events are re-fetched via REST on reconnect |
| Mobile networks drop | Client reconnects + resumes; location updates use `seq` numbers so stale/out-of-order ones are ignored |
| Fallback | If WebSocket fails, poll trip status every few seconds; push notifications for key events (driver arrived) |

---

## Scaling, bottlenecks & failures

| What breaks first | Why | Handling |
|---|---|---|
| **Location writes** | 250k/s, all to memory | Partition by city/cell; batch writes; adaptive update frequency |
| **Hot areas** (stadium, airport, New Year's Eve) | Thousands of riders + drivers in a few cells | Split hot partitions, cap nearby-car refreshes, airport **queues** (FIFO of waiting drivers instead of nearest-driver) |
| **Matching contention** | Many riders, few drivers in one area | Batch matching; CAS on driver state; single-owner per area |
| **ETA/routing service** | Called for every candidate | Cache ETAs per (cell, cell) pair for short periods; limit candidates to top 10–20 by distance |
| **Trip DB** | Writes per state change, reads for history | Shard by city; move trip history reads to replicas / a separate history store |
| **Payment provider slow/down** | External dependency | Async capture, retries with backoff, circuit breaker, queue captures; rides continue |
| **Location index node crash** | Live positions lost for that partition | Replica takes over, or rebuild from next updates within ~4 s; matching briefly sees fewer drivers |
| **WebSocket gateway crash** | Thousands of connections drop | Reconnect elsewhere; state recovered from trip service |
| **Kafka lag** | Consumers fall behind | Partition by `driver_id`/`city`; scale consumers; live tracking can skip old points and show the latest |
| **Retry storms** | Mobile apps retry together after a blip | Jittered backoff in clients; [rate limiting](../../../basics/06-building-blocks/07-rate-limiter.md) at the gateway; idempotency keys make retries safe |

### Regions and disaster recovery

- Natural shard key: **city/region**. Trips almost never cross regions, so each region can run a mostly independent copy of the stack ("cell-based" deployment) — a failure in one region doesn't touch others.
- **Region failure:** run [active-active](../../../advanced/07-multi-region-and-scale/02-active-active-vs-active-passive.md) across at least two data centers per geography. Trip data is replicated to the backup region; live location doesn't need to be — drivers simply re-report to the new region within seconds.
- **In-flight trips during failover:** the trip record must already be in the backup region (synchronous or near-synchronous replication for trips). A clever trick sometimes described for ride-hailing: the **driver's phone** also holds a copy of the current trip state, so a fresh region can rebuild in-flight trips from the apps if needed.

---

## Trade-offs summary

| Decision | Chosen | Gave up |
|---|---|---|
| Live location store | In-memory, partitioned by geography | Durability (acceptable: drivers re-report in seconds) |
| Geo index | H3 fixed hex grid | Density adaptivity of a quadtree (but moves are O(1)) |
| Location consistency | Eventual, a few seconds stale | Exact positions |
| Trip state | Strong consistency, conditional updates, ACID DB | Some write latency and simpler horizontal scaling |
| Matching | Nearest-by-ETA, batched in busy areas | A short delay before the first offer; algorithm complexity |
| Double-assignment prevention | CAS on driver state + conditional trip update | An extra round trip per offer |
| Offer strategy | One driver at a time with timeout | Slower match when drivers decline |
| Cross-service workflow | Saga + outbox events | Simplicity of one transaction; eventual completion of side effects |
| Payments | Pre-auth at request, async capture | Payment confirmation isn't instant at trip end |
| Surge | Stream-computed per cell, quote-locked | Real-time precision (smoothed, minute-level) |
| Regions | Cell/region-based isolation, active-active | Cost of duplicate infrastructure |

---

## Interview checklist

- Clarify scope: ride request + matching + tracking + payment; skip pool, food, chat.
- Estimate: **~250k location updates/s** (1M drivers / 4 s), tiny total size → in-memory.
- Separate the three worlds: **real-time location (eventual)**, **matching**, **trips & payments (strong)**.
- Geospatial index: explain cells (geohash/S2/H3); why a fixed grid suits moving points; k-ring search.
- Partition location by **geography**, sized by load; handle hot areas.
- Matching by **ETA**, not straight-line distance; mention **batched matching**.
- **No double booking:** atomic CAS on driver state + conditional trip update; idempotent accept.
- Trip **state machine** with guarded transitions; **transactional outbox** for events.
- **Surge:** stream processing over supply/demand per cell, smoothing, quote locks price.
- **Payments:** pre-auth → capture → ledger → payout as a saga; idempotency keys; circuit breaker.
- **WebSockets** are stateful → connection registry, reconnect logic, polling fallback.
- Failures: lost location node self-heals; payment outage doesn't stop rides; region failover with trip data replicated.
