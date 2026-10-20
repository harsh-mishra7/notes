# Chat System (WhatsApp) — Architecture

## Brief

**A chat system delivers short messages between users in real time — 1:1 and in small groups — and still delivers them later if the recipient is offline.**

The core loop: a sender's phone pushes a message over a persistent connection, the server stores it, finds the connection the recipient is on, and pushes it down. Then ticks flow back: ✓ sent, ✓✓ delivered, blue ✓✓ read. Add presence ("online", "last seen"), group fan-out, and media, and you have WhatsApp.

---

## The analogy that makes it click

**A chat system is a building full of pneumatic tubes, run by a front desk.**

- Every person in the building has a **tube permanently connected** to the mail room. → **WebSocket connection**
- When you send a note, it shoots down your tube. The mail room stamps it with a number, files a copy, and shoots it up the recipient's tube. → **store, sequence, deliver**
- If the recipient is out, the note waits in their **pigeonhole**, and the front desk texts them "you've got mail." → **offline storage + push notification**
- The recipient's tube sends back a tiny "got it" slip, then a "read it" slip. → **delivery and read receipts**
- For a group note, the mail room makes a copy for every member. → **group fan-out**

---

## Requirements

### Functional

| Requirement | Notes |
|---|---|
| **1:1 chat** | Text messages, delivered in real time |
| **Group chat** | Up to a few hundred members (WhatsApp's limit is in the hundreds to ~1,000) |
| **Offline delivery** | Messages wait on the server until the device comes online |
| **Receipts** | Sent ✓, delivered ✓✓, read (blue) |
| **Presence** | Online / last seen; typing indicator |
| **Message history** | Sync history to a new device (scope-dependent; WhatsApp keeps it mostly on device) |
| **Media** | Images, video, voice notes |
| **Push notifications** | When the app is in the background or closed |

### Non-functional

| Requirement | Target |
|---|---|
| **Low latency** | Delivery in well under a second when both users are online |
| **Ordering** | Messages within a conversation appear in the same order for everyone |
| **No loss, no duplicates** | A sent message is never lost, and a resend never shows twice |
| **High availability** | Chat is critical; tolerate server and data-centre failures |
| **Scale** | Billions of users, hundreds of millions of concurrent connections |
| **Privacy** | End-to-end encryption (server can't read content) |

Out of scope: voice/video calls, stories, payments.

---

## Back-of-the-envelope estimation

**Assumptions (estimates):**
- 500M daily active users
- Each sends ~40 messages/day
- Average text message ≈ 100 bytes payload; ~200 bytes with metadata
- 10% of messages are media, average 200 KB after compression

| Quantity | Arithmetic | Result |
|---|---|---|
| Messages/day | 500M × 40 | **20B/day** |
| Average write QPS | 20B / 86,400 | **~230K msg/s** |
| Peak (assume 3×; New Year's Eve is worse) | 230K × 3 | **~700K msg/s** |
| Concurrent connections | assume 30% of DAU online at peak | **~150M connections** |
| Chat servers | at ~100K connections/server (estimate; depends on hardware/tuning) | **~1,500 servers** |

**Storage:**
- Text: 20B × 200 B = **4 TB/day** → ~1.5 PB/year (if we keep history server-side)
- Media: 2B × 200 KB = **400 TB/day** → goes to [object storage](../../../basics/06-building-blocks/06-object-storage.md), not the message DB
- If we only hold messages **until delivered** (WhatsApp-style), the hot store is much smaller — most messages are deleted within seconds.

**Bandwidth (text only):** 230K/s × 200 B ≈ 46 MB/s in, similar out (more for groups). Media dominates bandwidth and is served via [CDN](../../../basics/06-building-blocks/04-cdn.md).

**Takeaway:** the hard limits are **number of open connections** and **write throughput** — not storage per se.

---

## API design

Two channels:
1. **WebSocket** for real-time traffic (send, receive, acks, presence) — see [real-time communication](../../../basics/01-networking-fundamentals/05-realtime-communication.md).
2. **HTTPS REST** for everything not real-time: login, media upload, history sync, group management.

### WebSocket frames

```json
// client → server: send
{ "type": "send", "client_msg_id": "c-6b1e...",       // UUID generated on device → idempotency
  "conversation_id": "conv_123", "body": "<ciphertext>", "ts_client": 1792000000123 }

// server → sender: ack (✓ sent — the server has it durably)
{ "type": "ack", "client_msg_id": "c-6b1e...", "message_id": "m_901", "seq": 4512 }

// server → recipient: new message
{ "type": "message", "conversation_id": "conv_123", "message_id": "m_901", "seq": 4512,
  "sender": "u_alice", "body": "<ciphertext>", "ts_server": 1792000000150 }

// recipient → server: receipts (✓✓ delivered, then read)
{ "type": "receipt", "conversation_id": "conv_123", "up_to_seq": 4512, "status": "delivered" }
{ "type": "receipt", "conversation_id": "conv_123", "up_to_seq": 4512, "status": "read" }

// presence / typing
{ "type": "typing", "conversation_id": "conv_123", "state": "start" }
```

### REST

```http
POST /v1/media/upload-url            → { "upload_url": "https://...signed...", "media_id": "md_77" }
GET  /v1/conversations/conv_123/messages?after_seq=4400&limit=100   ← catch-up sync
POST /v1/groups                      { "name": "Trip", "members": ["u_a","u_b","u_c"] }
POST /v1/groups/g_9/members          { "add": ["u_d"] }
```

The WebSocket is authenticated once at connect time with a token ([authentication & authorization](../../../basics/02-client-server-and-apis/04-authentication-and-authorization.md)).

---

## Data model

The message store is huge, append-only, and always read as "latest messages in conversation X" — a textbook fit for a **wide-column NoSQL store** (Cassandra / HBase / ScyllaDB). See [SQL vs NoSQL](../../../basics/04-databases/01-sql-vs-nosql.md) and why their [LSM trees](../../../advanced/03-storage-internals/01-b-trees-vs-lsm-trees.md) handle heavy writes well.

```
messages                          partition key: conversation_id   clustering: seq DESC
  conversation_id | seq | message_id | sender_id | body (ciphertext) | media_id | ts_server

inbox (undelivered queue per user)  partition key: user_id         clustering: inbox_ts
  user_id | conversation_id | seq | message_id          ← deleted once device acks

conversations / groups              (SQL or KV — small, relational, rarely changes)
  conversation_id | type (1:1|group) | created_at | name
  group_members:  conversation_id | user_id | role | joined_at

receipts                            partition key: conversation_id
  conversation_id | user_id | delivered_up_to_seq | read_up_to_seq

sessions (who is connected where)   Redis
  user_id → { chat_server: "cs-0412", device_id, connected_at }

presence                            Redis with TTL
  user_id → { status: online, last_seen: 1792000000 }
```

| Data | Store | Why |
|---|---|---|
| Messages, inbox | Wide-column (LSM) | Write-heavy, partition by conversation, range scans by seq |
| Groups, users | SQL | Small, relational, needs constraints |
| Sessions, presence | Redis | Hot, tiny, changes constantly, TTL-friendly |
| Media | Object storage + CDN | Large blobs |

Partitioning by `conversation_id` keeps one conversation's messages together and ordered ([sharding & partitioning](../../../basics/04-databases/05-sharding-and-partitioning.md)); [replication](../../../basics/04-databases/04-replication.md) (e.g. RF=3) gives durability.

---

## High-level architecture

```
   ┌────────┐                                                    ┌────────┐
   │ Alice  │                                                    │  Bob   │
   │ (app)  │                                                    │ (app)  │
   └───┬────┘                                                    └───▲────┘
       │ WebSocket                                         WebSocket │
       ▼                                                             │
 ┌───────────────┐                                         ┌─────────┴─────┐
 │ L4 Load       │                                         │ L4 Load       │
 │ Balancer      │                                         │ Balancer      │
 └───────┬───────┘                                         └─────────▲─────┘
         ▼                                                           │
 ┌───────────────┐   lookup Bob's server   ┌───────────────┐  ┌──────┴────────┐
 │ Chat server   │────────────────────────►│ Session store │  │ Chat server   │
 │  cs-0101      │                         │ (Redis)       │  │  cs-0412      │
 │ (stateful:    │                         │ user → server │  │ holds Bob's   │
 │  holds Alice) │                         └───────────────┘  │ connection    │
 └──┬─────────┬──┘                                            └──────▲────────┘
    │         │  route message to cs-0412 (direct RPC or per-server   │
    │         └──────────────── queue/topic) ─────────────────────────┘
    │ 1. persist + get seq
    ▼
 ┌───────────────────┐      ┌──────────────────┐      ┌───────────────────────┐
 │ Message service   │─────►│ Message store    │      │ Group service + DB    │
 │ (seq assignment,  │      │ (Cassandra, RF=3)│      │ members of conv       │
 │  dedup)           │      │ messages + inbox │      └───────────────────────┘
 └─────────┬─────────┘      └──────────────────┘
           │ recipient offline?
           ▼
 ┌───────────────────┐      ┌──────────────────┐      ┌───────────────────────┐
 │ Notification      │─────►│  APNs / FCM      │      │ Presence service      │
 │ system            │      └──────────────────┘      │ (Redis, heartbeats)   │
 └───────────────────┘                                └───────────────────────┘

 Media:  app ──HTTPS──► Media service ──signed URL──► Object storage ◄── CDN ◄── recipients
```

### Flow 1 — Alice sends Bob a message (both online)

1. Alice's app generates `client_msg_id` (UUID) and sends the frame over its WebSocket to chat server **cs-0101**.
2. cs-0101 calls the message service, which **deduplicates** on `client_msg_id`, assigns the next `seq` for the conversation, and writes to the message store (and Bob's inbox) — a quorum write so it's durable.
3. Server sends Alice an **ack** → her app shows ✓ (sent).
4. cs-0101 looks up Bob in the session store → he's on **cs-0412**. It forwards the message there (directly, or via a per-server topic on a [message queue](../../../basics/06-building-blocks/05-message-queues.md)).
5. cs-0412 pushes it down Bob's WebSocket. Bob's app sends a **delivered receipt** → server removes it from Bob's inbox, forwards the receipt to Alice → ✓✓.
6. When Bob opens the chat, a **read receipt** flows the same way → blue ✓✓.

### Flow 2 — Bob is offline

1. Steps 1–3 as before. Session lookup finds no live connection for Bob.
2. The message stays in Bob's **inbox** table. The message service triggers a push notification through the [notification system](../01-notification-system/architecture.md) ("Alice: New message" — with E2EE, the content isn't readable by the server, so the app decrypts on the device).
3. When Bob reconnects, his app sends "my last seq per conversation" (or the server reads his inbox), and the server streams everything pending. Bob acks → inbox cleared → Alice sees ✓✓.

### Flow 3 — Group message

1. Alice sends to `conv_g9`. Message service persists it **once** in `messages` with the next `seq` for that group.
2. A fan-out worker reads the member list (cached) and, for each member, writes an inbox pointer and routes to their chat server if online, or triggers push if offline.
3. Receipts are per member; Alice's "delivered/read" ticks turn blue only when **all** members have read (WhatsApp's "message info" shows per-member detail).

### Flow 4 — Media

1. App encrypts the file, requests a signed upload URL, uploads directly to object storage (chat servers never touch the bytes).
2. Sends a normal chat message containing `media_id` + decryption key (inside the E2E-encrypted body).
3. Recipient downloads via CDN, decrypts locally.

---

## Deep dives

### 1. Real-time delivery: connections and routing

Chat servers are **stateful** — each holds open sockets for specific users ([stateless vs stateful](../../../basics/02-client-server-and-apis/03-stateless-vs-stateful.md)). That changes how load balancing and routing work.

| Transport | Latency | Server cost | Verdict |
|---|---|---|---|
| Short polling | Up to the poll interval | Wasteful empty requests | ❌ |
| Long polling | Good | A held request per user; reconnect per message | OK fallback |
| **WebSocket** | Best, bidirectional | One persistent TCP connection per device | ✅ Default |
| SSE | Good, server→client only | Needs a second channel for sending | Not ideal for chat |

**Routing a message to the right server:**

| Option | How | Pros | Cons |
|---|---|---|---|
| **Session registry (Redis)** | On connect: `SET user → server`. Sender's server looks it up | Any user on any server; simple rebalancing | Extra lookup; registry must be HA |
| Consistent hashing of users to servers | `server = hash(user_id)` on the ring ([consistent hashing](../../../basics/05-distributed-systems-theory/03-consistent-hashing.md)) | No lookup needed | LB must route connections by user (L7/sticky); adding servers moves users |
| Pub/sub per user | Each server subscribes to topics for its users | Decoupled | Millions of topics; broker load |

**Recommendation:** session registry in Redis + a per-chat-server queue/RPC for forwarding. The [load balancer](../../../basics/06-building-blocks/01-load-balancer.md) for WebSockets is L4 (or L7 with upgrade support), picks the least-loaded server, and must support long-lived connections. Clients send **heartbeats** (every ~30 s) so dead connections are detected; the registry entry has a TTL refreshed by heartbeats.

**Deploys and crashes:** when a chat server dies, its users' connections drop, they reconnect (with jittered backoff to avoid a thundering herd) to another server, and the registry updates. Nothing is lost because messages were persisted before delivery.

### 2. Message ordering

Two messages sent close together must show in the same order on both phones. Wall-clock timestamps from devices (or even servers) are unreliable — clocks skew ([time & clocks](../../../advanced/01-consensus-and-coordination/06-time-and-clocks.md)).

| Option | How | Pros | Cons |
|---|---|---|---|
| Client timestamp | Sort by device time | Free | ❌ Wrong clocks → wrong order; easy to forge |
| Server timestamp | Sort by server receive time | Simple | Different servers' clocks skew; ties |
| Global ID generator (Snowflake-style) | Time-ordered 64-bit IDs | Roughly ordered globally | Only *roughly* ordered across machines |
| **Per-conversation sequence number** | Counter per `conversation_id`, incremented on write | Exact, gap-detectable order within a chat | Needs one writer (or atomic increment) per conversation |

**Recommendation:** **per-conversation `seq`**. We only need ordering *within a conversation*, never globally — that's the key insight. Route all writes for a conversation to the same partition owner (partition by `conversation_id`) or use an atomic counter (e.g. Redis `INCR conv:123:seq`, or a lightweight transaction in the store).

Bonus: sequences let clients **detect gaps**. If Bob has seq 4510 and receives 4512, he knows 4511 is missing and fetches it.

Note: if Alice and Bob send at the exact same instant, the server's order wins — both phones will show the same order, even if it differs from what each person "felt." That's acceptable.

### 3. Delivery guarantees and receipts

Mobile networks drop constantly. The protocol must survive a message being sent, lost, and resent.

```
Alice                 Server                     Bob
  │── send(c-6b1e) ──►│                           │
  │                   │ dedup c-6b1e, persist,    │
  │                   │ seq = 4512                │
  │◄── ack (✓) ───────│                           │
  │                   │── message seq 4512 ──────►│
  │                   │◄── delivered ≤ 4512 ──────│   (Bob's app dedups by message_id)
  │◄── ✓✓ ────────────│                           │
  │                   │◄── read ≤ 4512 ───────────│
  │◄── blue ✓✓ ───────│                           │
```

- **Sender side:** the app keeps the message in a local outbox and retries until it gets an ack. Retries carry the same `client_msg_id`, so the server dedups ([idempotency, retries & timeouts](../../../basics/05-distributed-systems-theory/04-idempotency-retries-timeouts.md)).
- **Server → recipient:** at-least-once. The server re-sends anything in the inbox not yet acked; the recipient's app dedups by `message_id`.
- **Receipts are cumulative** ("delivered up to seq 4512") — one receipt covers many messages, which hugely reduces receipt traffic.
- **Read-your-writes:** the sender's own message shows instantly from the local outbox, not after a server round trip ([consistency models](../../../basics/05-distributed-systems-theory/02-consistency-models.md)).

| Guarantee | Achieved by |
|---|---|
| No loss | Persist before ack; inbox until recipient acks; replication |
| No duplicates (user-visible) | `client_msg_id` dedup on server + `message_id` dedup on client |
| Order | Per-conversation `seq` |

### 4. Group chat fan-out

| Option | How | Pros | Cons |
|---|---|---|---|
| **Fan-out on write** (copy per member) | Store message once, write an inbox pointer per member and push to each | Fast reads; each member's sync is simple | Writes × group size |
| Fan-out on read | Members pull from the group's message log | One write | Each member must poll/scan every group they're in |

**Recommendation:** for chat groups (capped at hundreds of members), **fan-out on write** — store the body once, fan out lightweight pointers/deliveries. A 256-member group means 256 deliveries per message: fine. This is different from a [news feed](../03-news-feed/architecture.md) where one account can have millions of followers. Very large "broadcast channels" would switch to fan-out on read.

Member lists are read on every group message → cache them.

### 5. Presence (online / last seen / typing)

Presence is high-churn and low-value per update: perfect for Redis with TTLs ([caching](../../../basics/06-building-blocks/03-caching.md)), not the main DB.

- Heartbeat every ~30 s refreshes `presence:u_42` with a TTL of ~60 s. Key expires → user is offline; `last_seen` = last heartbeat.
- **Don't broadcast every change to every contact.** A user with 500 contacts going online/offline would create storms. Instead: push presence only to users who currently have the chat open, and fetch on demand when a chat is opened.
- **Typing indicators** are fire-and-forget: not stored, not retried. If one is lost, nobody cares.

### 6. End-to-end encryption (no note in the repo yet — brief overview)

With E2EE, messages are encrypted on the sender's device with keys only the recipients' devices hold; the server stores and forwards **ciphertext** it can't read. WhatsApp uses the Signal Protocol.

What it changes in the design:
- Server-side search, content moderation, and rich push previews aren't possible — the device does them.
- Each device has its own keys; groups need key distribution among members (sender keys), and adding/removing members means rotating keys.
- The server stores **public key bundles** per device in a key directory service so senders can start encrypted sessions with offline recipients.

For an interview: mention it, note what it prevents the server from doing, and keep the rest of the design unchanged.

---

## Scaling, bottlenecks & failures

| What breaks | Why | Fix |
|---|---|---|
| **Connection count** | ~150M concurrent sockets | Many chat servers tuned for high socket counts (epoll, small per-connection memory); scale horizontally |
| **Reconnect storm** after a server/DC failure | Millions reconnect at once | Jittered exponential backoff on clients; LB connection rate limits |
| **Session registry** | Every message does a lookup | Redis cluster, replicated; cache lookups briefly on chat servers |
| **Hot conversation / huge group** | One partition gets all writes | Cap group size; broadcast channels use a different (fan-out-on-read) design |
| **Message store writes** | ~700K/s peak | LSM-based wide-column store, partition by conversation, add nodes |
| **Chat server crash** | Users lose sockets | Messages already persisted; clients reconnect and sync from last `seq` |
| **Cross-region users** | Alice in India, Bob in the US | Users connect to nearest region; messages routed between regions; [geo-replication](../../../advanced/07-multi-region-and-scale/01-geo-replication.md) for the store |
| **Push provider outage** | Offline users not notified | Messages are still in the inbox; delivered on next app open |

**Storage growth:** if history lives server-side, add TTL/archival tiers. WhatsApp-style "delete after delivery" keeps the hot store small and is also a privacy feature.

---

## Trade-offs summary

| Decision | Chosen | Gave up |
|---|---|---|
| Transport | WebSocket | Stateless servers; LBs and deploys get harder |
| Routing | Session registry in Redis | One extra lookup per message; registry is a critical dependency |
| Ordering | Per-conversation `seq` | Global ordering across conversations (not needed) |
| Delivery | At-least-once + dedup at both ends | Slightly more client logic |
| Message store | Wide-column NoSQL, partitioned by conversation | Joins, ad-hoc queries, cross-conversation transactions |
| Group fan-out | On write, with group size cap | Unlimited group size |
| Presence | Redis + TTL, lazy updates | Perfectly real-time presence for every contact |
| Server-side retention | Delete after delivery (optional) | Easy multi-device history; server-side search |
| E2EE | Yes | Server-side search, moderation, rich previews |

---

## Interview checklist

- Clarify 1:1 vs group size, history retention, media, receipts, presence, E2EE
- Estimate **concurrent connections** — it drives chat server count
- WebSocket for real-time, REST for upload/history; LB must support long-lived connections
- Chat servers are **stateful** → session registry (user → server) in Redis, heartbeats with TTL
- **Persist before ack**; inbox per user for offline delivery; push via the notification system
- Ordering via **per-conversation sequence numbers**, not timestamps; gaps are detectable
- Idempotent sends with **client-generated message IDs**; at-least-once + dedup
- **Cumulative receipts** (delivered/read up to seq)
- Group fan-out on write (small groups); contrast with news-feed celebrity problem
- Wide-column LSM store partitioned by `conversation_id`; media in object storage + CDN
- Presence is cheap, lossy, and lazily propagated
- Mention E2EE and what it rules out on the server
