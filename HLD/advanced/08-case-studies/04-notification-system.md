# Design: Notification System

## Brief

**We're building a shared service that any team can call to send a user a push, SMS, email, or in-app notification — the core challenge is delivering reliably through slow, flaky third-party providers without spamming users or sending the same message twice.**

Without a central service, every product team integrates with APNs, Twilio, and SES on its own, reinvents retries, and ignores user preferences. A notification platform hides all of that behind one API: "notify user 42 with template `order_shipped`". It then decides **which channels** to use, **renders** the message, **respects** opt-outs and quiet hours, **rate-limits**, and hands the message to the right provider with retries.

The design is a pipeline of queues: one intake, one queue **per channel**, and channel workers that talk to providers — so a slow email provider never delays a time-sensitive push.

---

## Requirements

### Functional

- Channels: **mobile push** (iOS/Android), **SMS**, **email**, **in-app** (bell icon inbox).
- **Templates** with variables and localization (`"Your order {{order_id}} has shipped"`).
- **User preferences**: per channel and per category (marketing vs transactional), quiet hours, unsubscribe.
- **Scheduled** sends ("send at 9 AM user's local time") and bulk campaigns.
- Delivery tracking: sent, delivered, opened, failed.

### Non-functional

- **At-least-once delivery** to providers, with **dedup** so users don't see duplicates.
- **Low latency for transactional** messages (OTP SMS in seconds); marketing can be slow.
- **Isolation**: one failing channel or provider must not block others.
- **Per-user rate limiting** to avoid notification fatigue.
- Scale: ~1B notifications/day, bursts of 10x during campaigns.

### Out of scope

- Building our own SMS gateway or mail server — we use providers.
- Campaign authoring UI and A/B testing.
- Rich analytics dashboards (we emit events for them).

---

## Back-of-the-envelope estimates

Assumptions: **1B notifications/day**; mix = 60% push, 25% in-app, 12% email, 3% SMS; a notification record ~1 KB; keep 90 days of logs.

```
Average:        1B ÷ 86,400              ≈ 11,600 notifications/s
Campaign peak:  ~10x                     ≈ 115,000/s  (absorbed by queues, drained at provider limits)

Per channel (avg):
  push     60%  ≈ 7,000/s
  in-app   25%  ≈ 2,900/s
  email    12%  ≈ 1,400/s
  SMS       3%  ≈   350/s    (~30M SMS/day × ~$0.005–0.05 each → SMS is the expensive one)

Storage (notification log):  1B × 1 KB × 90 days   ≈ 90 TB
In-app inbox:  keep last 200 per user × 500M users × 500 B  ≈ 50 TB
```

| Provider | Typical constraint we must design around |
|---|---|
| APNs (Apple) | HTTP/2, many streams per connection; token-based auth; per-device-token errors (`410 Unregistered`) |
| FCM (Google) | Per-project quotas; batch/multicast options; returns invalid-token errors |
| Twilio / SNS SMS | Per-number throughput limits (e.g. ~1 msg/s per long code, more with short codes); carrier filtering |
| SES / SendGrid | Account send rate limits; bounce & complaint rates must stay low or the account gets suspended |

---

## API design

```
POST /v1/notifications
  headers: Idempotency-Key: <uuid>
  body: {
    "user_ids": [42],                     -- or "segment_id" for campaigns
    "template": "order_shipped",
    "params":   { "order_id": "A123", "eta": "Tue" },
    "category": "transactional",          -- transactional | marketing | security
    "channels": ["push", "email"]?,       -- optional override; else use defaults + prefs
    "priority": "high" | "normal" | "low",
    "send_at":  "2026-10-20T09:00:00"?,   -- optional; "local" timezone allowed
    "dedup_key": "order_shipped:A123"?    -- collapse duplicates for this user
  }
  202: { "notification_id": "n_789" }

GET  /v1/notifications/{id}               -- status per channel
GET  /v1/users/{id}/inbox?cursor=...      -- in-app notifications
PUT  /v1/users/{id}/preferences           -- { email: { marketing: false }, quiet_hours: "22:00-07:00" }
POST /v1/devices                          -- register push token { user_id, platform, token }
```

It returns **202 Accepted**, not 200 — the notification is queued, not delivered. The `Idempotency-Key` makes caller retries safe. See [Idempotency](../../basics/05-distributed-systems-theory/04-idempotency-retries-timeouts.md).

---

## Data model

```
templates                 -- SQL (small, versioned, read-heavy → cached)
  template_id, version, channel, locale, subject, body, category

user_preferences          -- KV (DynamoDB/Redis-backed), read on every send
  user_id → { channel: { category: on/off }, quiet_hours, timezone, locale }

device_tokens             -- SQL/KV
  user_id, device_id, platform (ios|android|web), token, last_seen, is_valid

contact_info              -- owned by user service; we read it
  user_id, email, email_verified, phone, phone_verified

notifications             -- Cassandra (write-heavy log, TTL 90 days)
  PRIMARY KEY (notification_id, channel)
  user_id, template_id, status (queued|sent|delivered|failed|suppressed), provider_msg_id,
  attempts, created_at, updated_at

inbox                     -- Cassandra, for in-app
  PRIMARY KEY (user_id, created_at DESC, notification_id)
  title, body, deep_link, read_at

dedup                     -- Redis, SET NX with TTL
  dedup:{user_id}:{dedup_key} → notification_id     TTL 24h
```

Preferences and templates are tiny and read constantly → aggressive [caching](../../basics/06-building-blocks/03-caching.md). The notification log is huge, append-heavy, and queried by ID → Cassandra with TTL.

---

## High-level design

```
 ┌─────────────┐ ┌─────────────┐ ┌─────────────┐
 │ Order svc   │ │ Auth svc    │ │ Campaign svc│     (callers)
 └──────┬──────┘ └──────┬──────┘ └──────┬──────┘
        └───────────────┼───────────────┘
                        ▼
              ┌──────────────────────┐        ┌──────────────┐
              │ Notification API     │───────►│ Scheduler    │ (send_at in future)
              │ validate, idempotency│        │ (time-bucket │
              └─────────┬────────────┘        │  store)      │
                        │ 1. enqueue          └──────┬───────┘
                        ▼                            │ due
              ┌──────────────────────┐◄──────────────┘
              │  Intake queue (Kafka)│
              └─────────┬────────────┘
                        ▼ 2.
              ┌──────────────────────────────────┐    ┌────────────────────┐
              │  Router / Processor              │◄──►│ Prefs, templates,  │
              │  prefs → channels → dedup →      │    │ tokens, rate limit │
              │  rate limit → render             │    │ (Redis + DB)       │
              └──┬────────┬─────────┬────────┬───┘    └────────────────────┘
          3.     ▼        ▼         ▼        ▼
            ┌────────┐┌────────┐┌────────┐┌────────┐
            │ push Q ││ SMS Q  ││email Q ││in-app Q│   (one queue per channel,
            └───┬────┘└───┬────┘└───┬────┘└───┬────┘    high/low priority lanes)
                ▼         ▼         ▼         ▼
            ┌────────┐┌────────┐┌────────┐┌─────────┐
            │ push   ││ SMS    ││ email  ││ in-app  │──► inbox DB + WebSocket
            │ workers││ workers││ workers││ workers │
            └─┬────┬─┘└───┬────┘└───┬────┘└─────────┘
              ▼    ▼      ▼         ▼
           APNs   FCM   Twilio     SES        4. provider callbacks (delivered/bounced)
                                                 ──► status updater ──► notifications log
              retry w/ backoff ──► after N fails ──► DLQ
```

**Main flow**

1. A caller sends `POST /notifications`. The API checks the idempotency key, writes the request, and enqueues it to Kafka. Returns `202`. If `send_at` is in the future, it goes to the scheduler instead.
2. The **Router** consumes it, loads user preferences, and decides the channel list (e.g. marketing + email opted out → push only). It checks **dedup** and **per-user rate limits**, renders the template per channel and locale, and looks up device tokens / email / phone.
3. It enqueues one message per channel to that channel's queue — **high-priority** (OTP, security) and **low-priority** (marketing) lanes are separate.
4. Channel workers call the provider with retries. Provider responses and later webhooks (delivered, bounced, opened) update the notification log.
5. In-app workers write to the inbox table and push a live update over the user's WebSocket if they're online.

---

## Deep dives

### 1. Queue per channel and provider isolation

If everything shared one queue, an SES slowdown would back up push notifications behind thousands of emails. Separate queues give **bulkheads**: each channel has its own backlog, worker pool, and scaling policy. See [Circuit Breaker and Bulkhead](../05-microservices-patterns/03-circuit-breaker-and-bulkhead.md) and [Message Queues](../../basics/06-building-blocks/05-message-queues.md).

Inside each channel:
- **Priority lanes**: OTP and security alerts go in a separate high-priority queue with reserved workers so a 50M-user marketing campaign can't delay a login code.
- **Throttle to provider limits**: workers use a token bucket matching the provider's allowed rate, so excess work waits in the queue instead of getting `429`s.
- **Circuit breaker + failover**: if Twilio error rates spike, trip the breaker and route SMS to a second provider (e.g. SNS or Vonage).
- **Handle permanent errors**: APNs `410 Unregistered` or FCM `UNREGISTERED` means the token is dead — mark it invalid and stop retrying. Email hard bounces → suppress that address.

### 2. Retries, idempotency, and dedup

Duplicates can sneak in at three layers, so we defend at each:

| Layer | Cause of duplicate | Defense |
|---|---|---|
| Caller → API | Caller times out and retries | `Idempotency-Key` stored with the response for 24h |
| Queue → worker | At-least-once redelivery after a worker crash | Worker checks `notifications` status before sending; skip if already `sent` |
| Business logic | Two services both notify "order shipped" | `dedup_key` per user: `SET dedup:{user}:{key} NX EX 86400` |

**Retries** use exponential backoff with jitter (1s, 2s, 4s, ... capped), only for **retryable** errors (timeouts, 5xx, 429). After N attempts → DLQ for inspection and replay.

The honest caveat: if a worker sends to the provider and crashes **before** recording `sent`, a retry will send again. Exactly-once delivery to an external provider isn't possible (see [Exactly-Once Semantics](../02-distributed-transactions/05-exactly-once-semantics.md)). Reduce the window by using provider-side idempotency where it exists (e.g. APNs `apns-collapse-id`, FCM `collapse_key` — the device shows only the latest), and accept rare duplicates for the rest.

To make sure a notification is enqueued if and only if the business event committed (e.g. order really shipped), callers should publish via the [Transactional Outbox](../02-distributed-transactions/03-transactional-outbox.md) rather than "write DB, then call API".

### 3. Templates, preferences, and per-user rate limiting

**Templates** are versioned and stored per channel and locale, because a push has 100 characters, an SMS 160 (GSM-7), and an email has a subject plus HTML. Rendering happens in the Router so channel workers only deal with final payloads. Cache compiled templates in memory.

**Preference check order** (cheap and strict first):

```
1. Is this category "must send"? (security, OTP, legal)  → ignore marketing opt-outs
2. Global unsubscribe / channel opt-out?                  → suppress, record "suppressed"
3. Quiet hours in user's timezone?                        → defer to end of quiet hours (not for urgent)
4. Contact valid? (verified email, live device token)     → else drop channel
5. Per-user rate limit exceeded?                          → drop or digest
```

**Per-user rate limiting** protects users from fatigue: e.g. max 5 marketing pushes/day, 1 per hour. Use a sliding-window counter in Redis keyed by `user:channel:category`. When over the limit, either drop low-priority messages or **batch them into a digest** ("You have 7 new likes"). See [Rate Limiter](../../basics/06-building-blocks/07-rate-limiter.md).

### 4. Scheduling and campaigns

"Send at 9 AM local time" for 50M users can't be 50M timers. Use a **time-bucketed store**: a table keyed by minute bucket (`2026-10-20T09:00`) holding notification IDs, partitioned so many scheduler workers can each scan a slice. Every minute, workers read the current bucket and push due items to the intake queue.

```
schedule_buckets
  PRIMARY KEY ((bucket_minute, shard), notification_id)

Scheduler worker (owns shards 0–15), every minute:
  for each owned shard: read bucket "09:00" → enqueue → mark done
```

Use [leader election](../01-consensus-and-coordination/01-leader-election.md) or lease-based shard ownership so each bucket shard is scanned by exactly one worker, and make the enqueue idempotent in case two workers overlap.

For **campaigns**, expand the segment in pages (a few thousand users per message) rather than creating 50M rows up front, and let the queues and provider throttles spread the sends out. Large campaigns should run in the low-priority lane only.

---

## Bottlenecks and trade-offs

| Problem | Fix | Trade-off |
|---|---|---|
| Slow provider blocks other channels | Queue + worker pool per channel | More infrastructure to run and monitor |
| Campaigns delay OTPs | Separate priority lanes, reserved capacity | Idle reserved capacity most of the time |
| Duplicate sends on retry | Idempotency keys, status checks, dedup keys, collapse IDs | Small window of duplicates remains; Redis dependency |
| Provider outage | Circuit breaker + secondary provider | Two integrations; cost/feature differences |
| Provider rate limits | Token-bucket throttling in workers | Large backlogs during campaigns |
| Notification fatigue | Per-user rate limits, digests, quiet hours | Some messages dropped or delayed |
| Dead device tokens waste sends | Mark invalid on provider error | Need token re-registration flow |
| Email reputation damage | Suppress hard bounces/complaints, separate marketing IP/domain | More setup; less reach |
| Preference lookups on every send | Cache prefs with short TTL | Opt-out can lag by seconds (must not lag for legal unsubscribes — invalidate on write) |

---

## Interview tips

- Draw the **queue per channel** early and explain why (isolation, different rate limits, different latency needs).
- Separate **transactional vs marketing** — interviewers love asking "what if a campaign delays password reset codes?"
- Be precise about delivery guarantees: at-least-once + dedup; exactly-once to Apple/Twilio is impossible.
- Mention handling **provider feedback**: invalid tokens, bounces, complaints.
- Common mistakes: calling providers synchronously in the API request, ignoring user preferences/quiet hours, one global queue, no per-user rate limits, forgetting time zones in scheduling.
- Nice extras: digests, fallback channel (push failed → SMS for critical alerts), tracking opens/clicks via redirect links.
