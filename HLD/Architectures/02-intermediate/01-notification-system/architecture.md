# Notification System — Architecture

## Brief

**A notification system is a shared internal service that lets any other service say "tell user X about Y" — and then figures out how (push, SMS, email, in-app), when, and whether to send it at all.**

Order service, payments, marketing, and chat should not each talk to APNs, FCM, Twilio, and an email provider directly. They call one service. That service checks the user's preferences, renders the message, queues it per channel, delivers it through third-party providers, retries failures, and records what happened.

---

## The analogy that makes it click

**A notification system is the post office of your company.**

- Departments (other services) drop off letters at the counter. They don't care whether it goes by truck, plane, or bike.
- The clerk checks the address book: "This customer said *no marketing mail*" or "prefers SMS over letters." → **preferences**
- Letters are sorted into separate bins: airmail, courier, local. → **one queue per channel**
- Each bin has its own couriers. If the airline is on strike, the airmail bin piles up but local delivery keeps going. → **isolation between channels**
- A courier who can't deliver tries again later, but never delivers the same letter twice. → **retries + dedup**
- Every letter gets a tracking number. → **delivery log**

---

## Requirements

### Functional

| Requirement | Notes |
|---|---|
| Send notifications via **push** (iOS/Android), **SMS**, **email**, **in-app** | Each channel has its own third-party provider |
| Triggered by internal services via an API | Transactional ("your order shipped") and bulk ("50% off today") |
| **User preferences** | Opt out per channel and per category; quiet hours |
| **Templates** | "Hi {{name}}, your order {{id}} shipped" with localisation |
| **Scheduled** notifications | "Send at 9 AM user's local time" |
| **Delivery tracking** | Status per notification: queued, sent, delivered, failed, opened |

### Non-functional

| Requirement | Target |
|---|---|
| **Reliability** | Never lose a notification that was accepted (at-least-once internally) |
| **No duplicates** | A user should not get the same OTP or "order shipped" twice |
| **Latency** | Transactional / OTP: seconds. Marketing: minutes is fine |
| **Scalability** | Absorb bursts — a marketing blast to 50M users |
| **Isolation** | A slow SMS provider must not delay push or OTPs |
| **Availability** | Accepting requests should stay up even if a provider is down |

Out of scope: building our own push gateway (we use APNs/FCM), the content of marketing campaigns.

---

## Back-of-the-envelope estimation

**Assumptions (estimates for a large consumer app):**
- 100M daily active users
- Average 10 notifications per user per day across all channels
- Mix: 80% push, 10% in-app, 8% email, 2% SMS

| Quantity | Arithmetic | Result |
|---|---|---|
| Notifications/day | 100M × 10 | **1B/day** |
| Average QPS | 1B / 86,400 s | **~12K/s** |
| Peak QPS (assume 5× avg; marketing blasts) | 12K × 5 | **~60K/s** |
| SMS/day | 1B × 2% | **20M/day (~230/s)** — the expensive one |
| Email/day | 1B × 8% | **80M/day** |

**Storage (notification log):**
- One record ≈ 500 bytes (IDs, channel, status, timestamps, rendered snippet)
- 1B × 500 B = **500 GB/day** → ~15 TB/month
- Keep 90 days hot → **~45 TB**; archive older to [object storage](../../../basics/06-building-blocks/06-object-storage.md)

**Device tokens and preferences:**
- 100M users × ~2 devices × ~200 B ≈ **40 GB** of tokens; preferences a few hundred bytes per user ≈ **30 GB**. Fits comfortably in a [cache](../../../basics/06-building-blocks/03-caching.md) cluster.

**Takeaway:** throughput is high but each message is tiny. The hard parts are **bursts**, **slow third parties**, and **not double-sending** — not raw storage.

---

## API design

An internal REST API (see [API styles](../../../basics/02-client-server-and-apis/02-api-styles.md)); gRPC is equally fine for service-to-service.

### Send a notification

```http
POST /v1/notifications
Idempotency-Key: order-98123-shipped
Content-Type: application/json

{
  "user_id": "u_42",
  "category": "order_updates",          // used for preferences + priority
  "template_id": "order_shipped_v3",
  "params": { "order_id": "98123", "eta": "Oct 22" },
  "channels": ["push", "email"],        // optional; default = template's channels
  "priority": "high",                   // high | normal | low
  "send_at": null                       // or "2026-10-21T09:00:00" + "timezone": "user"
}
```

```http
202 Accepted
{ "notification_id": "n_7f3a...", "status": "queued" }
```

- Returns **202**, not 200: accepted for delivery, not delivered yet.
- `Idempotency-Key` makes caller retries safe — same key → same `notification_id`, no second send.

### Bulk / campaign send

```http
POST /v1/campaigns
{ "segment_id": "inactive_30d", "template_id": "comeback_offer", "priority": "low",
  "send_at": "2026-10-21T10:00:00", "timezone": "user" }
```

The service expands the segment into per-user notifications itself, so the caller doesn't send 50M requests.

### Preferences and devices

```http
PUT  /v1/users/u_42/preferences   { "marketing": { "email": false, "push": true },
                                    "quiet_hours": { "start": "22:00", "end": "07:00" } }
POST /v1/users/u_42/devices       { "platform": "ios", "token": "a1b2...", "app_version": "5.2" }
GET  /v1/notifications/n_7f3a...  → { "status": "delivered", "channel": "push", ... }
```

---

## Data model

| Data | Store | Why |
|---|---|---|
| **Templates** | SQL (Postgres/MySQL) | Small, relational, versioned, rarely changes; cached in memory |
| **User preferences** | SQL or key-value + **Redis cache** | Read on *every* send → must be cached |
| **Device tokens** | Key-value / wide-column (by `user_id`) + cache | Lookup by user; one user, many devices |
| **Notification log** | Wide-column (Cassandra) or sharded SQL | Huge, append-heavy, queried by user or by ID |
| **Idempotency keys** | Redis with TTL (e.g. 24–48 h) | Fast "seen this?" check, auto-expiry |
| **Scheduled notifications** | DB table indexed by `send_at` | Polled by the scheduler |

```
templates
  template_id (PK) | version | channel | locale | subject | body | category

user_preferences
  user_id (PK) | category | channel | enabled | quiet_hours | timezone

devices
  user_id (partition key) | device_id | platform | token | last_seen | active

notification_log                              ← partition by user_id, cluster by created_at
  user_id | notification_id | channel | template_id | status
          | provider_msg_id | attempts | created_at | updated_at

scheduled
  notification_id (PK) | send_at (indexed) | payload | state (pending/claimed/done)
```

---

## High-level architecture

```
   ┌──────────────┐ ┌──────────────┐ ┌──────────────┐
   │ Order svc    │ │ Payments svc │ │ Marketing    │      (callers)
   └──────┬───────┘ └──────┬───────┘ └──────┬───────┘
          │ outbox → event  │ API call        │ campaign
          ▼                 ▼                 ▼
   ┌─────────────────────────────────────────────────┐
   │          API Gateway (auth, rate limit)         │
   └───────────────────────┬─────────────────────────┘
                           ▼
   ┌─────────────────────────────────────────────────┐     ┌────────────────┐
   │            Notification Service                 │────►│ Redis          │
   │ validate → idempotency check → prefs → render   │     │ prefs, tokens, │
   └──────┬──────────────────────────┬───────────────┘     │ idempotency    │
          │ send_at in future        │ send now            └────────────────┘
          ▼                          ▼
   ┌──────────────┐        ┌───────────────────────────────────────────────┐
   │ Scheduled DB │──────► │        Message queue / Kafka                  │
   │ + Scheduler  │        │ push.high  push.low  sms  email  in_app      │
   │ (leader)     │        └───┬────────┬─────────┬──────┬────────┬───────┘
   └──────────────┘            ▼        ▼         ▼      ▼        ▼
                         ┌─────────┐┌─────────┐┌──────┐┌──────┐┌────────┐
                         │ Push    ││ Push    ││ SMS  ││Email ││ In-app │  channel
                         │ workers ││ workers ││worker││worker││ worker │  workers
                         └────┬────┘└────┬────┘└──┬───┘└──┬───┘└───┬────┘
                              │ circuit breaker + per-provider rate limit
                              ▼          ▼        ▼       ▼        ▼
                         ┌─────────────────┐ ┌───────┐┌───────┐ ┌──────────┐
                         │  APNs  /  FCM   │ │Twilio ││ SES / │ │ WebSocket│
                         └────────┬────────┘ │/backup││SendGrid│ │ / inbox  │
                                  │          └───────┘└───────┘ └──────────┘
                                  ▼
                       ┌────────────────────┐   retry topic  ┌──────────────┐
                       │ Notification log   │◄────────────── │ Retry / DLQ  │
                       │ (Cassandra)        │  delivery      └──────────────┘
                       └────────────────────┘  callbacks / webhooks
```

### Flow 1 — Sending a transactional notification ("order shipped")

1. Order service commits the order update **and** an outbox row in the same DB transaction ([transactional outbox](../../../advanced/02-distributed-transactions/03-transactional-outbox.md)). A relay publishes it as an event → no "order shipped but notification lost" gap.
2. Notification service receives the request with an idempotency key. It checks Redis: seen before? → return the existing `notification_id`, stop.
3. It loads **preferences** (cache first). Order updates are allowed on push and email; quiet hours don't apply to transactional messages.
4. It loads **device tokens**, renders the template (in the user's locale), writes a `queued` row to the notification log.
5. It publishes one message per channel to the right queue: `push.high` and `email`.
6. Push workers consume, call APNs/FCM, and update the log to `sent` (with the provider's message ID).
7. Providers report delivery/bounces via callbacks or webhooks → log updated to `delivered` / `failed`. Opens/clicks come from the client app or tracking links.

### Flow 2 — Marketing blast to 50M users

1. Marketing creates a campaign with `priority: low` and a segment.
2. A campaign expander streams user IDs from the segment in batches (say 10K at a time) and writes them to the `push.low` / `email` queues — it doesn't build 50M messages in memory.
3. Low-priority workers drain at a controlled rate (provider limits + our own capacity). OTPs on `push.high` / `sms` keep flowing because they're on separate queues and workers.

### Flow 3 — Scheduled ("9 AM user's local time")

1. Stored in the `scheduled` table with `send_at` converted to UTC per user.
2. A scheduler polls `WHERE send_at <= now() AND state = 'pending'`, claims rows, and enqueues them. Only one scheduler instance should claim a given row — use [leader election](../../../advanced/01-consensus-and-coordination/01-leader-election.md) or row-level claiming (`SELECT ... FOR UPDATE SKIP LOCKED`).

---

## Deep dives

### 1. Reliability: retries without double-sending

Third-party calls fail all the time: timeouts, 5xx, throttling. We must retry ([idempotency, retries & timeouts](../../../basics/05-distributed-systems-theory/04-idempotency-retries-timeouts.md)) — but a retry after a *timeout* is dangerous, because the first attempt may actually have succeeded.

**Layers of dedup:**

| Layer | Mechanism | Protects against |
|---|---|---|
| Caller → service | `Idempotency-Key` stored in Redis with TTL | Caller retrying its HTTP call |
| Queue → worker | Worker checks log: status already `sent` for `(notification_id, channel)`? → skip | Queue redelivering after a worker crash |
| Worker → provider | Pass our ID as the provider's idempotency key where supported; otherwise accept rare duplicates | Timeout-then-retry to the provider |

**Retry policy:**

```
attempt 1 ──fail──► wait 1s ──► attempt 2 ──fail──► wait 4s ──► attempt 3 ...
           exponential backoff + jitter, max N attempts (e.g. 5)
                                │
                                ▼ still failing
                         Dead-letter queue (DLQ) → alert + manual inspection
```

- Retry only **retryable** errors: timeouts, 5xx, 429. A 400 "invalid token" is permanent → mark the device token inactive, don't retry.
- Retries go to a **separate retry topic** (with delay), so they don't block fresh messages.
- Expire stale messages: an OTP that's 10 minutes late is useless — drop it rather than send it.

**Recommendation:** at-least-once delivery inside the system + idempotent workers = **effectively once** for the user ([exactly-once semantics](../../../advanced/02-distributed-transactions/05-exactly-once-semantics.md) explains why true exactly-once across a third-party boundary isn't possible). The rare duplicate push is acceptable; the rare duplicate *charge* would not be, which is why this is a notification system and not a payment system.

### 2. Priority and isolation between channels

A 50M-user marketing blast must not delay a login OTP.

| Option | How | Pros | Cons |
|---|---|---|---|
| One shared queue | Everything in FIFO | Simple | ❌ OTP waits behind 50M promo pushes |
| Priority field in one queue | Workers pick high first | Fewer queues | Most brokers don't do true priority well; starvation risk |
| **Separate queue per channel × priority** | `push.high`, `push.low`, `sms`, ... each with its own worker pool | Hard isolation, independent scaling | More queues to operate |

**Recommendation:** separate queues per channel and priority with dedicated worker pools — the **bulkhead** pattern ([circuit breaker & bulkhead](../../../advanced/05-microservices-patterns/03-circuit-breaker-and-bulkhead.md)). If Twilio is slow, SMS workers back up; push workers don't notice.

Under extreme load, shed low priority first ([graceful degradation & load shedding](../../../advanced/06-reliability-and-observability/03-graceful-degradation-and-load-shedding.md)): pause marketing queues, keep transactional flowing.

### 3. Third-party providers: limits, failures, failover

Every provider has rate limits and outages. Workers must treat them as unreliable dependencies.

- **Rate limit outgoing calls** per provider (token bucket in Redis — see [rate limiter](../../../basics/06-building-blocks/07-rate-limiter.md)) to stay under contract limits and avoid being throttled.
- **Circuit breaker** per provider: after N consecutive failures, stop calling for a cool-down window instead of piling up timeouts.
- **Failover**: for SMS and email, keep a secondary provider (e.g. Twilio → another SMS vendor). When the breaker opens on the primary, route to the backup. Push has no real backup (APNs is the only way to reach iOS), so we just queue and retry.
- **Timeouts** short (a couple of seconds) so workers don't hang on a slow provider.

| Situation | Behaviour |
|---|---|
| Provider returns 429 | Back off, slow the worker's rate limiter |
| Provider 5xx / timeouts | Retry with backoff; breaker opens if sustained |
| Breaker open, backup exists | Route to backup provider |
| Breaker open, no backup | Messages wait in queue (durable); expire if past TTL |
| Invalid token / bounced email | Permanent failure; deactivate token / mark address bad |

### 4. Preferences, rate limits per user, and not being spammy

A notification system that annoys users gets the app uninstalled.

- **Preferences check** on every send: category × channel opt-in, quiet hours (in user's timezone), global unsubscribe. Legal requirements (e.g. unsubscribe links in marketing email) live here too.
- **Per-user frequency caps**: "max 3 marketing pushes per day." A counter per user per day in Redis — the same algorithm as the [rate limiter](../../../basics/06-building-blocks/07-rate-limiter.md), applied to outgoing messages.
- **Collapsing**: 20 "X liked your photo" events in a minute → one "X and 19 others liked your photo." Done by buffering per user for a short window before sending.
- Transactional (OTP, security alerts) bypass marketing caps and quiet hours.

Preferences are read on every send (60K/s peak) but change rarely → cache aggressively with a short TTL and invalidate on update.

### 5. Handling bursts (backpressure)

A campaign can enqueue 50M messages in minutes. Providers and workers can't go that fast.

- The **queue absorbs the burst** ([message queues](../../../basics/06-building-blocks/05-message-queues.md)); workers drain at a safe rate. That's the whole point of putting a queue here.
- Workers autoscale on **queue lag**, up to the provider's rate limit — beyond that, more workers don't help.
- The campaign expander itself is throttled so it doesn't flood the broker ([backpressure](../../../advanced/04-event-driven-architecture/05-backpressure.md)).
- Using [Kafka](../../../advanced/04-event-driven-architecture/01-kafka-internals.md) gives durable, replayable logs; partition by `user_id` so one user's notifications stay ordered.

---

## Scaling, bottlenecks & failures

| What breaks | Symptom | Fix |
|---|---|---|
| **Third-party provider down/slow** | Worker threads stuck, queue lag grows | Timeouts, circuit breaker, backup provider, bulkheads |
| **Marketing blast** | Queue depth spikes | Separate low-priority queues, throttled expander, autoscaling on lag |
| **Preferences DB overloaded** | Every send reads it | Redis cache; DB only on miss |
| **Notification log writes** | 12K–60K writes/s | Wide-column store (LSM, write-optimised), partition by user, TTL old rows |
| **Worker crash mid-send** | Message redelivered | Idempotent workers (check log before sending) |
| **Scheduler dies** | Scheduled notifications late | Leader election → standby takes over; rows claimed atomically |
| **Redis down** | Idempotency/prefs lookups fail | Fall back to DB for prefs; for idempotency, fall back to the log's `(notification_id, channel)` check — slower but still deduped |
| **Stale device tokens** | Lots of failed pushes | Remove tokens the provider reports as invalid; refresh on app open |

**Observability:** track per channel — enqueued, sent, delivered, failed, latency from request to provider ack, queue lag ([logs, metrics & traces](../../../advanced/06-reliability-and-observability/02-logs-metrics-traces.md)). Define SLOs like "99% of OTPs handed to the provider within 5 s" ([SLIs, SLOs & error budgets](../../../advanced/06-reliability-and-observability/01-sli-slo-error-budgets.md)). Note: we can only measure up to the provider; the last hop (phone actually showing it) is outside our control.

---

## Trade-offs summary

| Decision | Chosen | Gave up |
|---|---|---|
| Delivery guarantee | At-least-once + dedup ("effectively once") | Rare duplicates when a provider times out after succeeding |
| Sync vs async API | Async (202 + queue) | Caller doesn't know immediately if it was delivered |
| Queue layout | Per channel × priority | Operational simplicity of one queue |
| Preferences | Cached with short TTL | A just-changed opt-out might be ignored for a few seconds |
| Provider strategy | Primary + backup for SMS/email | Extra cost, two integrations to maintain |
| Stale messages | Expire (e.g. OTP TTL) | Some notifications never sent during long outages — on purpose |
| Log store | Wide-column, partitioned by user | Ad-hoc queries across all users need a separate analytics pipeline |

---

## Interview checklist

- Clarify channels, transactional vs marketing, scale, and whether scheduling is needed
- Single internal API; return **202** with a notification ID
- **Idempotency key** on the API + idempotent workers → no double sends
- **Transactional outbox** so business events don't lose their notification
- **Queue per channel and priority** → isolation; OTP never waits behind marketing
- Retries with **exponential backoff + jitter**, retry topic, **DLQ**, and TTL for stale messages
- **Circuit breaker + rate limiter** per provider; backup provider for SMS/email
- Preferences + device tokens **cached**; frequency caps per user; quiet hours in user's timezone
- Bursts absorbed by the queue; autoscale workers on lag up to provider limits
- Delivery tracking via provider callbacks; SLOs on time-to-provider
