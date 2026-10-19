# Design: Chat System

## Brief

**We're building a WhatsApp-style messenger for 1:1 and group chat — the core challenge is delivering every message in the right order, exactly once from the user's point of view, to users who are constantly connecting and disconnecting.**

Chat looks simple until you realize the sender and receiver are almost never connected to the same server, half your users are offline at any moment, and phones drop connections every time they go through a tunnel. You need **persistent connections** for real-time delivery, a **registry** to find which server holds a user's connection, **per-conversation ordering**, and a **store-and-forward** path for offline users.

The design: stateful WebSocket gateways at the edge, stateless chat services behind them, a wide-column store partitioned by conversation, and push notifications as the fallback when a user isn't connected.

---

## Requirements

### Functional

- 1:1 chat and group chat (up to ~500 members).
- Messages are delivered in real time when the recipient is online.
- Offline users receive messages when they reconnect, plus a push notification.
- **Delivery receipts**: sent (✓), delivered (✓✓), read (blue ✓✓).
- **Presence**: online / last seen.
- Message history synced across a user's devices.
- Text plus media (images/video sent as links to object storage).

### Non-functional

- **Low latency**: < 200 ms end-to-end when both users are online in the same region.
- **No lost messages** once the server has acked them; **no visible duplicates**.
- **Ordering**: messages in a conversation appear in the same order for every participant.
- High availability; a gateway crash should only cause clients to reconnect.
- Scale: 500M daily active users.

### Out of scope

- End-to-end encryption internals (Signal protocol) — mention that the server only stores ciphertext.
- Voice/video calls.
- Message search.

---

## Back-of-the-envelope estimates

Assumptions: **500M DAU**, each sends **40 messages/day**, average message **200 bytes** (with metadata), **~30%** of DAU connected at peak.

```
Messages/day:    500M × 40                    = 20 billion/day
Write QPS:       20B ÷ 86,400                 ≈ 230,000 msgs/s   (peak ~2x → ~500K/s)

Storage/day:     20B × 200 B                  = 4 TB/day
Storage/year:    4 TB × 365                   ≈ 1.5 PB/year  (×3 replication ≈ 4.5 PB)

Concurrent connections at peak:  500M × 30%   = 150M WebSockets
Per gateway server (~100K–500K conns, tuned): 150M ÷ 250K ≈ 600 gateway servers

Bandwidth (in): 500K/s × 200 B                ≈ 100 MB/s  (fan-out to groups multiplies egress)
```

| Resource | Number | Implication |
|---|---|---|
| Write QPS | ~500K/s peak | Needs a write-optimized, horizontally partitioned store |
| Open connections | ~150M | Gateway fleet is the biggest compute cost; connections are stateful |
| Storage | PB per year | Tier old messages to cheaper storage, or keep server-side only until delivered (WhatsApp style) |

---

## API design

Clients use **HTTPS** for login, history, and media upload, and a single long-lived **WebSocket** for real-time traffic. See [Real-time Communication](../../basics/01-networking-fundamentals/05-realtime-communication.md).

```
WebSocket frames (client → server)
  send        { client_msg_id, conv_id, body, media_url? }
  ack         { conv_id, seq }                 -- "I received up to seq"
  read        { conv_id, seq }                 -- "I've read up to seq"
  typing      { conv_id }
  heartbeat   {}

WebSocket frames (server → client)
  sent_ack    { client_msg_id, conv_id, seq, server_ts }    -- ✓
  message     { conv_id, seq, sender_id, body, server_ts }
  receipt     { conv_id, user_id, type: delivered|read, seq } -- ✓✓ / blue
  presence    { user_id, status, last_seen }

HTTP
  GET  /v1/conversations/{conv_id}/messages?before_seq=…&limit=50   -- history
  GET  /v1/sync?since={per-conv cursors}                            -- catch up after reconnect
  POST /v1/media  → pre-signed upload URL                           -- see Object Storage
  POST /v1/groups, POST /v1/groups/{id}/members
```

`client_msg_id` is a UUID the client generates. If the client retries a send after a timeout, the server sees the same ID and returns the original `seq` instead of storing a duplicate. See [Idempotency](../../basics/05-distributed-systems-theory/04-idempotency-retries-timeouts.md).

---

## Data model

```
messages                      -- Cassandra / ScyllaDB
  PRIMARY KEY ((conv_id, bucket), seq)     -- bucket = month, keeps partitions bounded
  seq            BIGINT        -- per-conversation, increasing
  message_id     UUID
  client_msg_id  UUID
  sender_id      BIGINT
  body           BLOB          -- ciphertext if E2EE
  media_url      TEXT
  server_ts      TIMESTAMP
  CLUSTERING ORDER BY (seq DESC)

conversations                 -- SQL or KV
  conv_id, type (direct|group), created_at, last_seq

conversation_members
  conv_id, user_id, role, joined_at, last_delivered_seq, last_read_seq

user_inbox                    -- per-user index of conversations, for the chat list
  PRIMARY KEY (user_id, last_activity_ts, conv_id)

connection_registry           -- Redis, TTL'd
  user:{user_id}:devices → { device_id: gateway_id, ... }

presence                      -- Redis
  presence:{user_id} → { status, last_seen }   TTL ~ 60 s
```

**Why a wide-column store for messages?** The workload is massive writes and "read the latest N messages of one conversation". Cassandra-style stores are LSM-based (very fast writes), partition by key across a [consistent hashing](../../basics/05-distributed-systems-theory/03-consistent-hashing.md) ring, and keep rows within a partition **sorted by the clustering key** — so "last 50 messages by `seq`" is one sequential read. See [B-Trees vs LSM Trees](../03-storage-internals/01-b-trees-vs-lsm-trees.md).

The `bucket` in the partition key stops a 10-year-old group chat from becoming one gigantic partition.

---

## High-level design

```
   ┌────────┐                                         ┌────────┐
   │ Alice  │                                         │  Bob   │
   └───┬────┘                                         └───▲────┘
       │ WebSocket                                        │ WebSocket
       ▼                                                  │
 ┌───────────┐    L4 LB (sticky per connection)     ┌───────────┐
 │ Gateway 1 │                                      │ Gateway 7 │
 └─────┬─────┘                                      └─────▲─────┘
       │ 1. send                                          │ 6. push frame
       ▼                                                  │
 ┌──────────────────┐ 2. assign seq  ┌────────────┐       │
 │   Chat Service   │───────────────►│  Sequencer │       │
 │   (stateless)    │                │ (per conv) │       │
 └──┬───────┬───────┘                └────────────┘       │
    │       │ 3. persist                                  │
    │       ▼                                             │
    │  ┌──────────────────┐                               │
    │  │ Message store    │                               │
    │  │ (Cassandra)      │                               │
    │  └──────────────────┘                               │
    │ 4. publish                                          │
    ▼                                                     │
 ┌──────────────────┐   5. lookup members' gateways  ┌────┴──────────────┐
 │  Kafka           │──────────────────────────────► │ Delivery workers  │
 │  (by conv_id)    │                                │                   │
 └──────────────────┘                                └──┬─────────┬──────┘
                                                        │         │ offline?
                            ┌───────────────────────────▼──┐   ┌──▼──────────────┐
                            │ Connection registry (Redis)  │   │ Push service    │
                            │ user → [gateway, device]     │   │ (APNs / FCM)    │
                            └──────────────────────────────┘   └─────────────────┘
```

**Send flow (Alice → Bob)**

1. Alice's app sends `send{client_msg_id, conv_id, body}` over her WebSocket to Gateway 1.
2. The Chat Service checks Alice is a member, dedups on `client_msg_id`, and gets the next `seq` for `conv_id`.
3. It writes the message to Cassandra. **Only after the write succeeds** does Alice get `sent_ack` (✓). This is the durability point.
4. It publishes the message to Kafka, partitioned by `conv_id` so a conversation's messages stay in order.
5. A delivery worker reads it, finds the members, and looks up each member's devices in the connection registry.
6. Bob is connected to Gateway 7 → the worker forwards the frame there; Gateway 7 pushes it down Bob's socket.
7. Bob's app sends `ack{conv_id, seq}`. The server updates `last_delivered_seq` and sends Alice a `delivered` receipt (✓✓).

**Bob is offline:** step 5 finds no live connection. The worker sends a push notification via APNs/FCM (see [Notification System](04-notification-system.md)). The message is already stored, so when Bob reconnects his app calls `/sync` with its last seen `seq` per conversation and pulls everything newer.

---

## Deep dives

### 1. WebSocket gateways and the connection registry

Gateways are the only **stateful** part: each holds hundreds of thousands of open sockets. Keep them dumb — they authenticate the socket, forward frames to the Chat Service, and push frames down. All business logic lives in stateless services behind them. See [Stateless vs Stateful](../../basics/02-client-server-and-apis/03-stateless-vs-stateful.md).

On connect, the gateway writes `user:{id}:devices[device_id] = gateway_id` to Redis with a TTL, refreshed by heartbeats. On clean disconnect it deletes the entry. If a gateway crashes, entries expire within the TTL, and clients reconnect (with jittered backoff, to avoid a thundering herd) to another gateway.

Routing to a gateway: either delivery workers call the gateway directly by address, or each gateway subscribes to its own channel (`gw:7`) on a pub/sub bus and workers publish there. The registry can briefly be wrong (stale entry) — that's fine, because the client will `/sync` on reconnect and pull anything it missed. **The database is the source of truth, the socket is just a fast path.**

### 2. Message ordering with per-conversation sequence numbers

Wall-clock timestamps from phones are wrong, and server clocks drift too (see [Time and Clocks](../01-consensus-and-coordination/06-time-and-clocks.md)). So we don't order by time. Each conversation gets a **monotonically increasing `seq`**: 1, 2, 3...

Ways to generate it:

| Option | How | Trade-off |
|---|---|---|
| Redis `INCR conv:{id}:seq` | Atomic counter per conversation | Fast; must survive Redis failover without reusing numbers (persist `last_seq`, or skip ahead on failover) |
| Single-writer per conversation | Route all sends for a `conv_id` to one owner (consistent hashing) that increments in memory | No extra hop; needs ownership handoff on failure |
| DB lightweight transaction | Compare-and-set on `conversations.last_seq` | Correct but slow under contention for busy groups |

We only need ordering **within a conversation**, not globally — so this scales horizontally: different conversations never coordinate. Clients display by `seq` and can detect gaps ("I have 41 and 43, fetch 42").

### 3. Delivery and read receipts

Receipts are just **cursors**, not per-message flags. Each member has `last_delivered_seq` and `last_read_seq` per conversation. "Bob read up to 57" implicitly covers 1–57. This turns millions of tiny updates into one small write per batch.

```
Alice sends seq 55, 56, 57
Bob's phone receives all three     → ack{seq: 57}   → last_delivered_seq = 57  → Alice sees ✓✓ on 55–57
Bob opens the chat                 → read{seq: 57}  → last_read_seq = 57       → Alice sees blue ✓✓
```

For **groups**, "delivered" usually means delivered to all members — compute it as `min(last_delivered_seq)` across members, and only show it in the per-message info view. Receipts are best-effort and can be batched/debounced; they're not worth the same durability as messages.

### 4. Group fan-out, offline delivery, and presence

**Group fan-out.** A message is **stored once** (in the conversation partition), then **delivered** to each member's devices. For a 500-member group that's 500 registry lookups and pushes — fine for delivery workers. Very large broadcast channels (100K+ members) switch to a **pull** model: members fetch when they open the channel, like a [news feed](03-news-feed.md).

**Offline delivery.** Because every message is persisted before ack, offline delivery is just "sync on reconnect": the client sends its last `seq` per conversation and gets everything after. The push notification is only a wake-up hint — if it's lost, nothing is lost. (WhatsApp keeps messages server-side only until all devices have them, then deletes; most other apps keep full history.)

**Presence.** Heartbeats every ~30 s set `presence:{user}` in Redis with a ~60 s TTL. No heartbeat → status expires → "last seen at T". Broadcasting presence to everyone who has you in their contacts is a huge fan-out, so:
- Only push presence to users **currently viewing** your chat (subscribe on open, unsubscribe on close).
- Debounce flapping (phone switching networks) by waiting a few seconds before announcing "offline".
- Treat presence as **best-effort, eventually consistent** — it's okay to be a few seconds wrong.

---

## Bottlenecks and trade-offs

| Problem | Fix | Trade-off |
|---|---|---|
| 150M stateful connections | Large gateway fleet, epoll-based servers, L4 load balancing | Deploys must drain connections gracefully; reconnect storms |
| Gateway crash drops many users at once | Jittered reconnect + `/sync` catch-up | Brief delay; spike on registry/store |
| Duplicate messages on client retry | `client_msg_id` dedup | Need to keep recent IDs (short TTL index) |
| Hot group conversation | Single-writer sequencer per conv, batched fan-out | One conv's throughput limited by one owner |
| Huge partitions for old chats | Time bucket in partition key | History reads may touch multiple buckets |
| Presence fan-out explodes | Subscribe-on-view, TTL heartbeats | Presence slightly stale |
| Cross-region users | Home region per conversation, replicate async | Extra latency for remote members. See [Geo-Replication](../07-multi-region-and-scale/01-geo-replication.md) |
| Push provider throttling | Collapse multiple messages into one notification | Less detail in the push |

---

## Interview tips

- Start by separating **connection handling** (stateful gateways) from **message logic** (stateless services). Interviewers want to see that split.
- Explain the **durability point**: ack the sender only after the message is persisted.
- Ordering: say "**per-conversation sequence number**, not timestamps" — and why global ordering is unnecessary.
- Show how offline users catch up via **cursor-based sync**; push is just a hint.
- Common mistakes: storing receipts per message per user, broadcasting presence to all contacts, assuming the sender and receiver are on the same server, ignoring multi-device.
- Likely probes: "What happens if the gateway dies mid-send?" (client retries with the same `client_msg_id`), "How do you scale a 100K-member channel?" (switch to pull).
