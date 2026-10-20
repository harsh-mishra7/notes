# Ticket Booking (BookMyShow / Ticketmaster) — Architecture

## Brief

**A ticket booking system lets people browse events, pick specific seats, hold them for a few minutes while they pay, and end up with a confirmed ticket — without ever selling the same seat twice.**

Most of the time it is a quiet read-heavy catalog. A few times a year, a superstar's concert goes on sale and a million people hit "Book" in the same second for 50,000 seats. The design has to be boringly correct (no double-booking) and survive those spikes.

---

## The analogy that makes it click

**A theatre box office on the morning a famous band's tickets go on sale.**

- A long **queue forms outside** before the doors open. A guard lets people in a few at a time, so the counter isn't crushed. → **virtual waiting room**
- At the counter, the clerk shows you the **seating chart** (some seats already crossed out). → **seat map**
- You point at two seats. The clerk puts a **"reserved — 10 minutes" sticker** on them while you count your cash. Nobody else can take them. → **seat hold**
- You pay → the sticker becomes a **"SOLD" stamp**. → **booking confirmed**
- You walk away without paying → the sticker is peeled off and the seats go back on the chart. → **hold expiry**
- Two clerks must never sell the same seat. They share **one master seating chart**, and only one pen can mark a seat at a time. → **concurrency control**

---

## Requirements

### Functional

| # | Requirement |
|---|---|
| F1 | Browse/search events by city, date, genre; view event and show details |
| F2 | See a **seat map** for a show with live availability |
| F3 | **Hold** one or more seats for a fixed time (e.g. 10 minutes) |
| F4 | Pay and **confirm** the booking; get a ticket (email/app/QR) |
| F5 | Holds that aren't paid for **expire** and seats return to the pool |
| F6 | Cancel a booking (refund per policy) |
| F7 | Support both **reserved seating** (seat A12) and **general admission** (any of 5,000 standing spots) |
| F8 | During big sales, put users in a **fair waiting room** |

### Non-functional

| Requirement | Target / reasoning |
|---|---|
| **No double-booking** | Hard requirement. Seat inventory must be **strongly consistent**. |
| **No double-charging** | Retries must be idempotent. |
| **High availability for browsing** | Catalog can be slightly stale; it can be served from cache/CDN. |
| **Spike tolerance** | 100x+ normal traffic for minutes at on-sale time. |
| **Fairness** | Roughly first-come, first-served; bots shouldn't win. |
| **Latency** | Seat map < 200 ms; hold request < 500 ms (p99) under normal load. |

The key split: **browsing is AP-friendly, booking is CP.** We pick consistency over availability for the seat inventory ([CAP theorem](../../../basics/05-distributed-systems-theory/01-cap-theorem.md)): it's better to say "try again" than to sell seat A12 twice.

---

## Back-of-the-envelope estimation

All numbers are **estimates** for a large national platform.

**Assumptions**

- 50M monthly active users; 10M daily active users
- 1M tickets sold per day on a normal day
- Avg 2.5 tickets per booking → 400k bookings/day
- Browse-to-book ratio ≈ 100 : 1 (people look a lot more than they buy)
- 5,000 venues, avg 3 screens/halls, 5 shows/day → ~75k shows/day; avg 300 seats per show (cinemas dominate)

**Normal day QPS**

```
Bookings:       400,000 / 86,400 s          ≈   5 bookings/s   (peak ×5 ≈ 25/s)
Hold requests:  ~3 holds per booking         ≈  15/s           (peak ≈ 75/s)
Reads:          400,000 × 100 / 86,400       ≈ 460 reads/s     (peak ×5 ≈ 2,500/s)
```

Normal traffic is small. **One decent Postgres primary could handle it.** The design is driven by the spike.

**Flash sale (the real problem)**

```
Stadium concert: 50,000 seats
Users arriving in the first minute: 1,000,000
Each refreshes / clicks ~1 request every 2 s while waiting

1,000,000 users × 0.5 req/s        = 500,000 req/s at the front door
Seats that can possibly be sold    = 50,000
→ 95% of these users WILL NOT get a ticket, no matter how fast we are
```

If those 500k req/s hit the seat inventory database directly, it dies. So the job is: **absorb 500k req/s at the edge, and let only a few thousand req/s reach the inventory.** If we admit ~2,000 users/s and each spends ~3 minutes picking and paying, that's ~360k users through in 3 minutes — more than enough to sell 50k seats.

**Storage**

```
show_seats rows/day:    75,000 shows × 300 seats        = 22.5M rows/day
row size ≈ 100 B                                        ≈ 2.25 GB/day
keep 1 year of shows hot:  2.25 GB × 365                ≈ 820 GB   (then archive)

bookings:  400k/day × ~1 KB × 365                       ≈ 150 GB/year
```

Small enough for a handful of sharded relational databases. Storage is not the challenge; **contention** is.

**Bandwidth**

```
Seat map payload ≈ 20 KB (stadium: ~200 KB, compressed)
2,500 reads/s × 20 KB  ≈ 50 MB/s normal peak     → mostly CDN/cache
```

---

## API design

All write endpoints take an **`Idempotency-Key`** header so a retried request returns the original result instead of holding or charging twice ([Idempotency, retries & timeouts](../../../basics/05-distributed-systems-theory/04-idempotency-retries-timeouts.md)).

### Browse

```http
GET /v1/events?city=mumbai&date=2026-11-02&q=coldplay
GET /v1/events/{event_id}/shows
GET /v1/shows/{show_id}/seatmap
```

```json
{
  "show_id": "sh_9031",
  "version": 18234,
  "sections": [
    { "name": "Gold", "price": 4500,
      "seats": [ {"id": "G-A1", "status": "AVAILABLE"},
                 {"id": "G-A2", "status": "HELD"},
                 {"id": "G-A3", "status": "BOOKED"} ] }
  ]
}
```

### Waiting room (only active during high-demand sales)

```http
POST /v1/queue/{event_id}/join          → { "ticket": "q_7f2...", "position": 48211, "eta_sec": 540 }
GET  /v1/queue/{event_id}/status?ticket=q_7f2...
     → { "state": "WAITING", "position": 1302 }
     → { "state": "ADMITTED", "access_token": "eyJ...", "expires_in": 900 }
```

### Hold → book

```http
POST /v1/holds
Idempotency-Key: 3b1c-...
Authorization: Bearer <user token>
X-Access-Token: eyJ...           (waiting-room pass, if sale is gated)

{ "show_id": "sh_9031", "seat_ids": ["G-A1", "G-A4"] }
```

```json
201 Created
{ "hold_id": "h_55a1", "seat_ids": ["G-A1","G-A4"], "amount": 9000,
  "expires_at": "2026-11-02T10:10:00Z" }

409 Conflict
{ "error": "SEATS_UNAVAILABLE", "unavailable": ["G-A4"] }
```

```http
POST /v1/bookings
Idempotency-Key: 9d0e-...
{ "hold_id": "h_55a1", "payment_method_id": "pm_123" }
→ 202 Accepted { "booking_id": "b_8812", "status": "PENDING_PAYMENT" }

GET    /v1/bookings/{booking_id}         → { "status": "CONFIRMED", "tickets": [...] }
DELETE /v1/holds/{hold_id}               → release early
POST   /v1/bookings/{booking_id}/cancel
```

Booking returns `202` because payment is asynchronous (the gateway may take seconds or call back via webhook). The client polls or gets a push.

---

## Data model

```
venues      (venue_id PK, name, city, address, layout_json)
seats       (venue_id, seat_id, section, row, number, kind)      ← physical seats, rarely change
events      (event_id PK, title, artist, genre, description, ...)
shows       (show_id PK, event_id, venue_id, start_time, sale_opens_at, status)

show_seats  (show_id, seat_id, status, price,                    ← THE hot table
             hold_id, hold_expires_at, booking_id, version,
             PRIMARY KEY (show_id, seat_id))
             status ∈ AVAILABLE | HELD | BOOKED

holds       (hold_id PK, show_id, user_id, seat_ids[], amount,
             expires_at, status)                                  status ∈ ACTIVE | CONVERTED | EXPIRED | RELEASED
bookings    (booking_id PK, hold_id UNIQUE, user_id, show_id,
             amount, status, payment_id, created_at)              status ∈ PENDING_PAYMENT | CONFIRMED | FAILED | CANCELLED
payments    (payment_id PK, booking_id, gateway_ref, idempotency_key UNIQUE, status)
outbox      (id PK, aggregate_id, event_type, payload, created_at, sent)

-- General admission: no seat rows, just a counter per section
ga_inventory (show_id, section, capacity, sold, held, version)
```

| Data | Store | Why |
|---|---|---|
| `show_seats`, `holds`, `bookings`, `payments` | **Relational DB (Postgres/MySQL)**, sharded by `show_id` | Needs [ACID transactions](../../../basics/04-databases/03-acid-and-transactions.md) and row-level atomic updates. Everything for one show lives on one shard, so a booking is a **single-shard transaction**. |
| Events, venues, shows (catalog) | Relational DB + **search index** (Elasticsearch) | Rarely changes; full-text and filter search |
| Seat map snapshot | **Redis cache** + short TTL | Read 100x more than written ([Caching](../../../basics/06-building-blocks/03-caching.md)) |
| Event pages, images | **CDN** | Static, global ([CDN](../../../basics/06-building-blocks/04-cdn.md)) |
| Waiting-room queue | **Redis** (sorted set / counters) | Huge write rate, ephemeral |

**Sharding by `show_id`** ([Sharding & partitioning](../../../basics/04-databases/05-sharding-and-partitioning.md)) keeps each booking transaction on one shard. The downside: one massive show is one hot shard. That's handled by the waiting room, not by splitting the show.

---

## High-level architecture

```
                          ┌───────────────────────────────┐
   Users / Apps ─────────►│  CDN + WAF + bot protection   │◄── static event pages, images
                          └──────────────┬────────────────┘
                                         │
                          ┌──────────────▼────────────────┐
                          │  Virtual Waiting Room         │  (only for gated sales)
                          │  queue tickets, admission     │──► Redis (queue state)
                          └──────────────┬────────────────┘
                                         │ admitted users only
                          ┌──────────────▼────────────────┐
                          │ API Gateway                   │  auth, rate limit per user/IP,
                          │                               │  validates waiting-room token
                          └───┬───────────┬───────────┬───┘
                              │           │           │
            ┌─────────────────▼──┐ ┌──────▼────────┐ ┌▼──────────────────┐
            │ Catalog / Search   │ │ Inventory     │ │ Booking Service   │
            │ Service            │ │ (Seat) Service│ │ (saga orchestrator)│
            └───┬──────────┬─────┘ └──┬─────────┬──┘ └───┬─────────┬─────┘
                │          │          │         │        │         │
        ┌───────▼──┐ ┌─────▼─────┐ ┌──▼───────┐ │   ┌────▼────┐ ┌──▼───────────┐
        │ Catalog  │ │ Elastic-  │ │ Redis    │ │   │ Payment │ │ Booking DB   │
        │ DB       │ │ search    │ │ seat-map │ │   │ Service │ │ (same shard  │
        └──────────┘ └───────────┘ │ cache    │ │   └────┬────┘ │  as seats)   │
                                   └──────────┘ │        │      └──────┬───────┘
                                   ┌────────────▼──────┐ │             │ outbox
                                   │ Inventory DB      │ │      ┌──────▼───────┐
                                   │ sharded by show_id│ │      │ Outbox relay │
                                   │ (primary+replicas)│ │      └──────┬───────┘
                                   └────────▲──────────┘ │             │
                                            │      ┌─────▼──────┐ ┌────▼──────────┐
                                ┌───────────┴───┐  │ Payment    │ │ Kafka         │
                                │ Hold-expiry   │  │ gateway    │ │ booking events│
                                │ sweeper       │  │ (Stripe,   │ └────┬──────────┘
                                └───────────────┘  │  Razorpay) │      │
                                                   └────────────┘  ┌───▼───────────────┐
                                                                   │ Notification,     │
                                                                   │ ticket/QR, analytics│
                                                                   └───────────────────┘
```

In practice the Inventory Service and Booking Service write to the **same sharded database** (seats, holds and bookings for a show co-located), so "hold seats" and "confirm booking" are each one local transaction.

### Flow 1: Browse and view seat map

1. User searches → Catalog Service → Elasticsearch. Event pages and images come from the CDN.
2. User opens a show → Inventory Service returns the seat map from **Redis** (TTL ~1–2 s, or invalidated on change).
3. On a cache miss, read from a **read replica** and repopulate. Slight staleness is fine — the hold step re-checks against the primary.

### Flow 2: Hold seats

1. Client sends `POST /holds` with seat IDs and an `Idempotency-Key`.
2. Gateway checks auth, per-user rate limit, and (if gated) the waiting-room token.
3. Inventory Service runs **one transaction on the show's primary shard**: atomically flip all requested seats from `AVAILABLE` → `HELD` (see Deep dive 1). All seats or none.
4. Insert a `holds` row with `expires_at = now() + 10 min`.
5. Return `hold_id`. Invalidate/update the seat-map cache so others see the seats as taken.

### Flow 3: Pay and confirm

1. Client sends `POST /bookings {hold_id}`. Booking Service creates a `bookings` row `PENDING_PAYMENT` (unique on `hold_id` → no duplicate booking per hold).
2. Booking Service calls Payment Service with an idempotency key derived from `booking_id`.
3. Payment succeeds (sync response or webhook) → **one transaction**: seats `HELD → BOOKED` *only if still held by this hold*, booking → `CONFIRMED`, hold → `CONVERTED`, insert an `outbox` row.
4. [Outbox relay](../../../advanced/02-distributed-transactions/03-transactional-outbox.md) publishes `BookingConfirmed` to Kafka → notification service sends email/SMS and generates the QR ticket.
5. Payment fails → booking `FAILED`, seats stay held until expiry (user can retry) or are released.

### Flow 4: Hold expiry

1. A sweeper job runs every few seconds: `UPDATE show_seats SET status='AVAILABLE', hold_id=NULL WHERE status='HELD' AND hold_expires_at < now()`.
2. Seats return to the pool; the seat map cache is invalidated.
3. The hold query in Flow 2 also treats an expired hold as available (lazy expiry), so even a slow sweeper never blocks sales.

---

## Deep dives

### 1. Preventing double-booking: optimistic vs pessimistic locking

Two users click seat A12 at the same instant. Both read "AVAILABLE". Both try to take it. Exactly one must win. This is **concurrency control**, and there are two families:

**Pessimistic locking — "lock first, then work."** Assume a conflict *will* happen. Grab an exclusive lock on the row before reading it; everyone else waits until you commit.

```sql
BEGIN;
SELECT * FROM show_seats
 WHERE show_id = 'sh_9031' AND seat_id IN ('G-A1','G-A4')
 FOR UPDATE;                       -- row locks; other transactions block here
-- app checks all are AVAILABLE
UPDATE show_seats SET status='HELD', hold_id='h_55a1', hold_expires_at=now()+'10 min'
 WHERE show_id='sh_9031' AND seat_id IN ('G-A1','G-A4');
COMMIT;                            -- locks released
```

**Optimistic locking — "work first, check at the end."** Assume conflicts are rare. Don't lock. Read the row with its `version`, then write only if the version hasn't changed. If 0 rows were updated, someone beat you — retry or report failure.

```sql
-- read: seat G-A1 is AVAILABLE, version = 7
UPDATE show_seats
   SET status='HELD', hold_id='h_55a1', version = version + 1
 WHERE show_id='sh_9031' AND seat_id='G-A1' AND version = 7;
-- rows affected = 1 → you won ✅     rows affected = 0 → someone else changed it ❌
```

```
Pessimistic                              Optimistic
 A: lock row ──► check ──► write ──► unlock     A: read v7 ──────────► write if v7 ✅ (now v8)
 B:   wait ......................► lock ──►      B: read v7 ──────────► write if v7 ❌ 0 rows
      (B blocked the whole time)                   (no waiting; loser finds out at the end)
```

| | **Pessimistic (`SELECT ... FOR UPDATE`)** | **Optimistic (version / compare-and-set)** | **Distributed lock (Redis/ZooKeeper)** |
|---|---|---|---|
| How | DB row locks held during the transaction | Conditional `UPDATE ... WHERE version = ?` | Lock key per seat outside the DB |
| Low contention | Fine, but pays lock cost every time | ✅ Fastest, no blocking | Extra network hop |
| High contention | Requests queue on locks; risk of deadlocks if seats locked in different orders | Many retries / failures, wasted work | Same contention, plus lock-expiry edge cases |
| Correctness | ✅ Strong | ✅ Strong | ⚠️ Needs fencing tokens; DB must still enforce |
| Gotchas | Lock seats in **sorted order** to avoid deadlocks; keep transactions short | Must check rows-affected | Lock and DB can disagree on failure ([Distributed locks](../../../advanced/01-consensus-and-coordination/04-distributed-locks.md)) |

**Recommendation:** a **single atomic conditional update** — the compare-and-set idea of optimistic locking, using the seat's *status* as the condition:

```sql
UPDATE show_seats
   SET status='HELD', hold_id=:hold, hold_expires_at=now()+interval '10 minutes'
 WHERE show_id=:show AND seat_id = ANY(:seats)
   AND (status='AVAILABLE' OR (status='HELD' AND hold_expires_at < now()));
-- if rows_affected != number of seats requested → ROLLBACK (all-or-nothing)
```

- No read-then-write gap, no long-held locks, one round trip.
- The database is the single source of truth. Don't put the "real" decision in Redis.
- For a user's multi-seat request, wrap it in a transaction and roll back if any seat fails.
- Why it's safe: the row-level write lock taken by `UPDATE` plus the re-checked `WHERE` clause means two concurrent updates can't both match the same `AVAILABLE` row (under Postgres's default Read Committed, the second updater re-evaluates the condition after the first commits and finds `HELD`).

**General admission** (no seat numbers) is the same idea on a counter:

```sql
UPDATE ga_inventory SET held = held + :qty
 WHERE show_id=:show AND section='FLOOR' AND sold + held + :qty <= capacity;
```

A single counter row becomes a [hot key](../../../advanced/07-multi-region-and-scale/04-hot-keys-and-hot-partitions.md) at stadium scale. Fix: split capacity into **N sub-buckets** (e.g. 20 rows of 250 each) and pick one at random; fall back to others if empty.

### 2. Seat holds and expiry

A hold is a **temporary lease** on a seat. Where does it live?

| Option | How | Pros | Cons |
|---|---|---|---|
| **Redis key with TTL** (`SET seat:sh_9031:G-A1 h_55a1 NX EX 600`) | Redis auto-expires | Fast, built-in expiry | Two sources of truth (Redis + DB); Redis failover can lose holds → double-hold risk |
| **DB columns `hold_id`, `hold_expires_at`** + sweeper | Expiry is a timestamp; sweeper and lazy check free it | One source of truth, transactional with booking | Sweeper lag (fixed by lazy expiry in the `WHERE`) |
| **Delayed message** ("release h_55a1 in 10 min") | Queue fires at expiry | No polling | Message loss/delay; still needs DB as truth |

**Recommendation:** keep holds **in the DB** with an expiry timestamp. Use **lazy expiry** in the hold query (Deep dive 1) for correctness and a **sweeper** only to make the seat map look accurate. Optionally mirror holds in Redis just to render the seat map quickly.

Hold duration is a product trade-off: too short and people fail at payment; too long and seats sit idle during a sale. Typical values are 5–15 minutes. Show a countdown timer in the UI.

### 3. Hold → pay → confirm as a saga

Payment is an external call that can be slow, time out, or succeed after we've given up. We can't hold a DB transaction open across it. So the booking is a [saga](../../../advanced/02-distributed-transactions/02-saga-pattern.md): a chain of local steps, each with a compensating action.

```
 Step                       Compensation if a later step fails
 ─────────────────────────  ──────────────────────────────────
 1. Hold seats (local tx)   → release seats
 2. Charge payment          → refund
 3. Confirm booking (local) → (terminal)
 4. Send ticket (async)     → retry until it succeeds
```

The nasty edge case: **payment succeeds after the hold expired** and someone else took the seat.

| Option | Behaviour |
|---|---|
| Extend the hold while payment is `IN_PROGRESS` | Mark hold `PAYING` and push `hold_expires_at` out (bounded, e.g. +5 min); sweeper skips it. Prevents most races. |
| Confirm step re-checks ownership | `UPDATE ... SET status='BOOKED' WHERE hold_id=:hold AND status='HELD'`. If 0 rows → seat is gone → **auto-refund** and tell the user. |

**Recommendation:** do both. And every call to the payment gateway carries an idempotency key (e.g. `booking_id`), so a retried charge never bills twice. Confirmation emails go through the [transactional outbox](../../../advanced/02-distributed-transactions/03-transactional-outbox.md) so "booking committed but email never sent" can't happen.

### 4. Flash sales and the virtual waiting room

At on-sale time 1M users want 50k seats. Options for the front door:

| Option | What happens | Verdict |
|---|---|---|
| **Let everyone in, autoscale** | DB contention explodes; seat maps go stale instantly; everyone gets errors | ❌ Inventory DB can't scale like stateless servers |
| **Rate limit only** ([Rate limiter](../../../basics/06-building-blocks/07-rate-limiter.md)) | Random users get 429s; winners are whoever retries fastest (bots) | ⚠️ Protects servers, but unfair |
| **Load shedding** ([Graceful degradation](../../../advanced/06-reliability-and-observability/03-graceful-degradation-and-load-shedding.md)) | Drop excess requests | ⚠️ Safety net, not a user experience |
| **Virtual waiting room** | Users get a place in line; admitted at a controlled rate | ✅ Fair, protects the backend, honest UX |
| **Lottery / registration** | Pre-register; random winners get access codes | ✅ Fairest against bots; changes the product |

**What a virtual waiting room is:** a separate, very cheap, highly scalable layer that sits *in front of* the booking flow. It doesn't touch inventory at all. It only does three things:

1. **Hand out a place in line.** When a user arrives (or at sale start, randomize everyone who arrived early so refreshing at 9:59:59 doesn't matter), give them a signed **queue ticket** with a sequence number. Implemented with a Redis `INCR` counter or a sorted set, sharded if needed.
2. **Admit at a controlled rate.** A controller advances a "now serving up to #N" pointer by, say, 2,000 per second. The rate is tuned from backend health (inventory DB latency, error rates, seats remaining) — a feedback loop.
3. **Issue an access token.** When a user's number is reached, they get a short-lived signed token (JWT, ~15 min). The API gateway rejects hold/booking calls without a valid token.

```
   1M users ──► [ Waiting room page (static, CDN) ]
                        │ poll status every ~10–30 s (cheap: compare my# with serving#)
                        ▼
                [ Queue service + Redis ]  serving# += 2,000/s  ◄── feedback from inventory health
                        │ my# ≤ serving#  → signed access token
                        ▼
                [ API gateway: token valid? ] ──► Hold / Book  (~2k new users/s, steady)
```

Why it works:

- The waiting room page is **static** and status checks are tiny reads — scales on CDN and Redis, not on the DB.
- The inventory database sees a **flat, predictable load** instead of a wall. This is the [message-queue](../../../basics/06-building-blocks/05-message-queues.md) idea (buffer bursts, process at a steady rate) applied to people.
- When seats run out, **stop admitting** and show "sold out" to everyone still waiting — instead of letting them hit errors.

Anti-bot measures go here too: CAPTCHA before getting a queue ticket, one ticket per verified account, device fingerprinting, per-account purchase limits.

### 5. Seat map reads during a hot sale

Every admitted user loads the seat map and it changes every second.

| Option | Pros | Cons |
|---|---|---|
| Read from DB primary | Exact | Kills the primary |
| Cache with 1–2 s TTL | Cheap, absorbs reads | Users click seats that just went |
| Push updates (WebSocket / SSE) of seat-status deltas | Fresh UI, fewer full reloads | Connection fan-out at 100k+ users |
| Section-level availability first ("Gold: 120 left"), seat map on drill-down | Much smaller payloads | Extra click |

**Recommendation:** cache with a very short TTL (or invalidate on change) and accept staleness — the hold step is the real check, and a `409` lists exactly which seats were lost so the UI can suggest neighbours. For stadiums, also offer **"best available"**: the server picks seats, which avoids everyone fighting over the same front-row seats.

---

## Scaling, bottlenecks & failures

| What breaks first | Why | Mitigation |
|---|---|---|
| **The hot show's DB shard** | All writes for one show hit one primary | Waiting room caps admission rate; short transactions; GA counter sub-buckets; dedicated shard for mega-events (pre-provisioned before the sale) |
| **Seat-map reads** | 100k users refreshing | Redis + CDN for static layout; send only the status diff |
| **Bots** | Scripts hold seats to scalp them | WAF, CAPTCHA, per-account hold limits (e.g. max 6 seats), rate limits per user/IP/card |
| **Payment gateway slow/down** | External dependency | Timeouts + idempotent retries; circuit breaker; extend holds while payment pending; second gateway |
| **Waiting-room Redis** | Massive status polling | Shard by event; clients poll with jitter; status cached at the edge for a few seconds |
| **DB primary fails mid-sale** | Failover takes seconds | Synchronous replica in the same region to avoid losing committed bookings; pause admission during failover |
| **Duplicate client retries** | Flaky mobile networks | `Idempotency-Key` on every write; unique constraints (`bookings.hold_id`, `payments.idempotency_key`) |
| **Notification backlog** | Burst of 50k confirmations | Async through Kafka; tickets also visible in-app immediately |

**Graceful degradation order** when overloaded: turn off recommendations and search suggestions → serve seat maps only from cache → slow the waiting room admission rate → (never) relax inventory consistency.

**Multi-region:** catalog and waiting room can be served from every region. Inventory for a given show should have **one primary region** (usually near the venue); writes from other regions go there. Multi-primary inventory would reintroduce double-booking.

---

## Trade-offs summary

| Decision | Chosen | Gave up |
|---|---|---|
| Consistency for seats | Strong (single primary per show, ACID) | Some availability during failover; cross-region write latency |
| Concurrency control | Atomic conditional update (optimistic-style CAS) | Pessimistic locks' "wait your turn" behaviour; losers get a 409 and must pick again |
| Where holds live | DB with expiry timestamp + lazy expiry | Redis's automatic TTL convenience |
| Sharding key | `show_id` | Even load — one huge show is one hot shard |
| Spike handling | Virtual waiting room with controlled admission | Instant access; users wait minutes |
| Seat map freshness | Short-TTL cache | Users sometimes pick seats that just went |
| Payment | Async saga with compensation | Simple single transaction; must handle late-success refunds |
| Notifications | Outbox + Kafka | Instant email; adds a component |

---

## Interview checklist

- Clarify: reserved seats vs general admission; hold duration; max seats per user.
- Say early: **browse is read-heavy and can be stale; booking must be strongly consistent.**
- Estimate the normal load (small) and the flash-sale load (huge) — the spike drives the design.
- Shard by `show_id` so a booking is a single-shard ACID transaction.
- Explain **optimistic vs pessimistic locking**, then use an atomic `UPDATE ... WHERE status='AVAILABLE'` and check rows affected.
- Holds = DB rows with `expires_at`; lazy expiry + sweeper.
- Booking is a **saga**: hold → pay → confirm; handle "payment succeeded after hold expired" with refund.
- Idempotency keys on every write; unique constraints as the last line of defence.
- **Virtual waiting room**: queue tickets, controlled admission rate, signed access tokens, stop admitting when sold out.
- Bots: CAPTCHA, per-account limits, rate limiting.
- Outbox → Kafka for confirmations and tickets.
- Name what breaks first (hot show shard) and how you protect it.
