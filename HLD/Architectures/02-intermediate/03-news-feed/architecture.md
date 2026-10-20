# News Feed — Architecture

## Brief

**A news feed shows each user a scrolling list of recent posts from the people and pages they follow — built so that opening the app is instant, even though the feed is different for every user.**

Writing a post is rare; reading feeds is constant. So the whole design is about doing work **ahead of time** (when someone posts) to make the read cheap — except for celebrities, where doing it ahead of time would be absurdly expensive.

---

## The analogy that makes it click

**A news feed is a newspaper delivery service.**

- **Fan-out on write = home delivery.** When a new edition is printed, a copy is dropped at every subscriber's door. Reading is instant — you open the door, the paper is there. But a paper with 50 million subscribers means 50 million deliveries per edition.
- **Fan-out on read = going to the newsstand.** Nothing is delivered. When you want to read, you visit each newsstand you care about and gather the latest pages. No wasted deliveries, but reading is slow if you follow 500 newsstands.
- **The hybrid:** small local papers are home-delivered. The giant national paper isn't — you grab it at the stand on your way and slip it in with your delivered ones.

That hybrid is the answer to this problem.

---

## Requirements

### Functional

| Requirement | Notes |
|---|---|
| **Publish a post** | Text, images, video, links |
| **View feed** | Posts from people/pages I follow, newest (or best) first |
| **Infinite scroll** | Paginate through older posts |
| **Follow / unfollow** | Changes what appears in the feed |
| **Likes / comments counts** shown on each post | Counts can be approximate / slightly stale |

### Non-functional

| Requirement | Target |
|---|---|
| **Feed load latency** | p99 < ~200 ms for the first page |
| **Read-heavy** | Reads outnumber writes by ~100× or more |
| **Freshness** | A new post may take a few seconds to show up for followers — acceptable ([CAP theorem](../../../basics/05-distributed-systems-theory/01-cap-theorem.md): favour availability) |
| **Read-your-own-posts** | The author must see their own post immediately |
| **Availability** | Feed should always load something, even if slightly stale |
| **Scale** | Hundreds of millions of DAU; accounts with tens of millions of followers |

Out of scope: ads, search, the ML ranking model itself (we design where it plugs in).

---

## Back-of-the-envelope estimation

**Assumptions (estimates):**
- 300M daily active users
- Each user opens the feed 10 times/day → each open loads one page of 20 posts
- 10% of DAU post once per day → 30M posts/day
- Average user follows 200 accounts; average follower count ~200, but a long tail with **10M+**
- Post metadata ≈ 1 KB; media stored separately

| Quantity | Arithmetic | Result |
|---|---|---|
| Feed reads/day | 300M × 10 | **3B/day** |
| Feed read QPS | 3B / 86,400 | **~35K/s avg, ~100K/s peak (3×)** |
| Posts/day | 300M × 10% | **30M/day** |
| Post write QPS | 30M / 86,400 | **~350/s avg** |
| Fan-out writes (push to every follower) | 30M × 200 avg followers | **6B feed inserts/day (~70K/s)** |

**Storage:**
- Posts: 30M × 1 KB = **30 GB/day** → ~11 TB/year (metadata only)
- Media: say 20% of posts have a 500 KB image → 6M × 500 KB = **3 TB/day** → [object storage](../../../basics/06-building-blocks/06-object-storage.md) + [CDN](../../../basics/06-building-blocks/04-cdn.md)
- Precomputed feed cache: keep the latest **~500 post IDs** per active user. Each entry ≈ 16 B (post ID + score/timestamp) → 500 × 16 B = 8 KB/user × 300M ≈ **2.4 TB** of RAM across a Redis cluster (before replication). Large but feasible; storing only IDs (not post bodies) is what makes it fit.

**Takeaway:** 350 posts/s turns into ~70K feed writes/s because of fan-out. And one 10M-follower account posting creates 10M writes on its own — that's the problem.

---

## API design

REST with **cursor-based pagination** ([API styles](../../../basics/02-client-server-and-apis/02-api-styles.md)) — offset pagination breaks when new posts arrive at the top while you scroll.

### Publish a post

```http
POST /v1/posts
Idempotency-Key: 5f2c-...
{ "text": "Sunset at the beach", "media_ids": ["md_88"], "visibility": "followers" }

201 Created
{ "post_id": "p_1849...", "created_at": "2026-10-20T18:01:00Z" }
```

Media is uploaded first to a signed object-storage URL; the post only references `media_ids`.

### Get feed

```http
GET /v1/feed?limit=20
GET /v1/feed?limit=20&cursor=eyJzY29yZSI6MTc5MjAwMDAwMCwiaWQiOiJwXzE4MDAifQ

200 OK
{
  "posts": [
    { "post_id": "p_1849", "author": { "id": "u_7", "name": "Asha", "avatar": "https://cdn/..." },
      "text": "Sunset at the beach", "media": [{ "url": "https://cdn/.../md_88.jpg" }],
      "like_count": 132, "comment_count": 9, "liked_by_me": false, "created_at": "..." }
  ],
  "next_cursor": "eyJzY29yZSI6MTc5MTk5OTAwMCwiaWQiOiJwXzE3OTAifQ"
}
```

The cursor is an opaque, encoded "last (score, post_id) I returned" — the next page starts strictly after it.

### Follow

```http
POST   /v1/users/u_7/follow
DELETE /v1/users/u_7/follow
```

---

## Data model

| Data | Store | Why |
|---|---|---|
| **Posts** | Sharded SQL or wide-column, sharded by `post_id` (or author) | Source of truth; read by ID in bulk ("hydration") |
| **Social graph** (follows) | Sharded SQL / graph-ish KV with [read replicas](../../../basics/04-databases/04-replication.md) | Two lookups: "who do I follow" and "who follows me" |
| **Feed cache** | Redis sorted sets, one per user | Precomputed list of post IDs — the read model |
| **Post cache** | Redis / Memcached | Hot posts' bodies, so hydration avoids the DB |
| **Counters** (likes, comments) | Separate counter store / cache | Very hot writes; approximate is fine |
| **Media** | Object storage + CDN | Large blobs |

```
posts                         shard key: post_id   (secondary index on author_id, created_at)
  post_id | author_id | text | media_ids | visibility | created_at

follows                       stored twice, for both lookup directions
  following:  follower_id | followee_id | created_at       (shard by follower_id)
  followers:  followee_id | follower_id | created_at       (shard by followee_id)

user_posts (author timeline)  partition: author_id, clustering: created_at DESC
  author_id | created_at | post_id

feed:{user_id}  (Redis ZSET)  member = post_id, score = timestamp (or rank score)
  ZADD feed:u_42 1792000000 p_1849
  ZREVRANGE feed:u_42 0 19            ← first page
  ZREMRANGEBYRANK feed:u_42 0 -501    ← trim to newest 500
```

The feed cache is deliberate **denormalization** ([normalization vs denormalization](../../../basics/04-databases/06-normalization-vs-denormalization.md)): we copy post IDs into every follower's feed so reading needs no join across 200 authors.

---

## High-level architecture

```
                               ┌──────────────┐
                               │   Clients    │
                               └──────┬───────┘
                                      │
                            ┌─────────▼─────────┐        ┌────────┐
                            │ LB / API Gateway  │        │  CDN   │◄── media
                            └───┬───────────┬───┘        └───▲────┘
                 WRITE PATH     │           │   READ PATH    │
               ┌────────────────▼──┐     ┌──▼─────────────────┴──┐
               │   Post service    │     │     Feed service      │
               └───┬───────────┬───┘     └──┬──────────┬─────────┘
                   │           │            │          │ hydrate post IDs
          persist  │           │ event      │ get IDs  ▼
                   ▼           ▼            │   ┌───────────────┐   ┌──────────┐
           ┌────────────┐ ┌──────────────┐  │   │ Post cache    │──►│ Posts DB │
           │  Posts DB  │ │ Kafka:       │  │   │ (Redis)       │   │ (sharded)│
           │  (sharded) │ │ post_created │  │   └───────────────┘   └──────────┘
           └────────────┘ └──────┬───────┘  │
                                 ▼          │       merge celebrity posts
                        ┌─────────────────┐ │   ┌──────────────────────────┐
                        │ Fan-out workers │ │   │ user_posts (author       │
                        │ (skip celebs)   │ │   │ timelines) for celebs I  │
                        └───┬─────────┬───┘ │   │ follow                   │
            who follows     │         │     │   └──────────────────────────┘
            the author?     ▼         │     ▼
                  ┌───────────────┐   │  ┌──────────────────────────────────┐
                  │ Social graph  │   └─►│ Feed cache (Redis ZSET per user) │
                  │ (+ replicas,  │      │ feed:u_42 → [p_1849, p_1790,...] │
                  │  cache)       │      └──────────────────────────────────┘
                  └───────────────┘
                                         ┌──────────────────────┐
                                         │ Ranking service      │ (optional: reorders
                                         │ (scores candidates)  │  candidates on read)
                                         └──────────────────────┘
```

This is [CQRS](../../../advanced/04-event-driven-architecture/03-cqrs.md) in practice: the **write model** is the posts DB; the **read model** is the per-user feed cache, kept up to date asynchronously by events.

### Flow 1 — Write path (a normal user posts)

1. Client uploads media to object storage, then `POST /v1/posts`.
2. Post service writes the post to the posts DB and the author's `user_posts` timeline, returns `201`.
3. It publishes a `post_created` event to [Kafka](../../../advanced/04-event-driven-architecture/01-kafka-internals.md) (via an outbox, so the event isn't lost if the service crashes after the DB write).
4. Fan-out workers consume the event, page through the author's followers from the social graph, and for each follower do `ZADD feed:{follower} ts post_id` + trim — pipelined in batches of thousands ([message queues](../../../basics/06-building-blocks/05-message-queues.md) make this async and retryable).
5. The author's own feed is updated synchronously (or the client inserts the post locally) → **read-your-own-writes** ([consistency models](../../../basics/05-distributed-systems-theory/02-consistency-models.md)).

### Flow 2 — Read path (open the app)

1. `GET /v1/feed` → Feed service reads `ZREVRANGE feed:u_42 0 19` — the 20 newest post IDs (sub-millisecond).
2. It also fetches recent posts from the few **celebrities** u_42 follows (their `user_posts` timelines, heavily cached) and merges them by timestamp.
3. **Hydration:** multi-get post bodies from the post cache (fall back to DB on miss), author profiles from the user cache, counts from the counter store, and "did I like this" from a like cache.
4. Filter out deleted/blocked/private posts, optionally re-rank, return with `next_cursor`.
5. Images load from the CDN in parallel.

### Flow 3 — Follow / unfollow

- **Follow:** add the edge; optionally backfill the follower's feed with the followee's last few posts (async).
- **Unfollow:** remove the edge; either remove that author's posts from the feed cache, or just filter them out at read time (cheaper, lazy).

---

## Deep dives

### 1. Fan-out on write vs fan-out on read (the core question)

| | **Fan-out on write (push)** | **Fan-out on read (pull)** |
|---|---|---|
| When work happens | When a post is created | When a feed is opened |
| Feed read cost | O(1): read one precomputed list | O(#followees): query every followed author, merge |
| Post write cost | O(#followers) writes | O(1) |
| Read latency | ✅ Very fast | ❌ Slow for users who follow many accounts |
| Celebrity posts | ❌ 10M writes for one post | ✅ No problem |
| Inactive users | ❌ Wasted writes into feeds nobody reads | ✅ No waste |
| Freshness | Seconds of lag while fan-out runs | Always fresh |

**Recommendation: hybrid.**
- **Normal users** (followers below a threshold, e.g. ~10K–100K — a tunable estimate): fan-out on write.
- **Celebrities** (above the threshold): don't fan out. Their posts live only in their own `user_posts` timeline; followers **pull and merge** them at read time. Since any user follows only a handful of celebrities, the read-time merge is a few extra cached lookups.
- **Inactive users** (haven't logged in for, say, 30 days): skip fan-out to them. If they come back, rebuild their feed on read (pull model) once, then resume push.

This is the classic answer Twitter/X described publicly for its home timeline, and it maps cleanly onto [hot keys & hot partitions](../../../advanced/07-multi-region-and-scale/04-hot-keys-and-hot-partitions.md): the celebrity is a hot key on the write side, and we break the hotness by switching that key to a different strategy.

### 2. The celebrity problem, in more detail

Even with the hybrid, celebrities stress the system in other ways:

| Stress | Cause | Mitigation |
|---|---|---|
| Write fan-out | 10M followers | Hybrid: pull for celebs (above) |
| **Read hot key** | Millions of followers reading the celeb's `user_posts` and the post body at once | Replicate the hot key across cache nodes, or local in-process cache on feed servers with a short TTL |
| **Counter hot key** | Millions of likes on one post | Sharded counters (`likes:p_1:{0..N}`) summed on read; or batch increments in a stream processor |
| Fan-out spike for "almost celebs" | An account with 500K followers still triggers a big fan-out | Rate-limit fan-out workers; prioritise active followers first; [backpressure](../../../advanced/04-event-driven-architecture/05-backpressure.md) on the queue |

### 3. Feed storage and pagination

**Feed cache shape:** Redis sorted set per user, score = timestamp (or rank), member = post ID. Store **IDs only** — post content changes (edits, like counts) and duplicating it into millions of feeds would be a nightmare to keep in sync.

**Bounded size:** keep the newest ~500 IDs. Scrolling past that falls back to a pull query against followees' timelines — rare, so slower is OK.

**Cache miss:** a returning user with no feed cache → rebuild by pulling from followees' timelines (fan-out on read), then store it. This also means the feed cache can be **lost entirely** and rebuilt — it's a derived read model, not the source of truth.

**Pagination:**

| Method | Problem |
|---|---|
| `?offset=40` | New posts at the top shift everything → duplicates or skipped posts while scrolling |
| **Cursor** (`after score=X, id=Y`) | ✅ Stable; `ZREVRANGEBYSCORE feed:u (X -inf LIMIT 0 20` |

Encode the cursor opaquely (base64 JSON) so clients don't build it themselves and you can change its internals later.

### 4. Ranking (no note in the repo yet — where it plugs in)

Reverse-chronological is the simple baseline. Most real feeds rank: posts from close friends, with high engagement, or of a type you like get boosted.

How it fits without changing the architecture:

```
 candidates (feed cache IDs + celeb posts, say 500)
        │
        ▼
 feature lookup (author affinity, post age, engagement so far, media type)
        │
        ▼
 ranking model scores each candidate ──► top 20 returned, rest kept for next page
```

- **Candidate generation** = the fan-out machinery above. **Ranking** = a scoring step on read.
- Precompute expensive features offline; keep the online scoring fast (tens of ms budget).
- Cache the ranked list for a short time so pagination is consistent within a session.

In an interview, say you'd start chronological and add a ranking service that reorders the candidate set; don't design the ML model.

### 5. Freshness and consistency

- Fan-out is async → a follower may see a post a few seconds late. Acceptable ([CAP theorem](../../../basics/05-distributed-systems-theory/01-cap-theorem.md)).
- The **author** must see their post immediately → write to their own feed synchronously, or have the client show it optimistically.
- **Deletes**: don't chase the post ID through millions of feeds. Mark the post deleted in the posts DB; hydration drops it on read. Lazy cleanup later.
- **Privacy changes / blocks**: also enforced at hydration time — the feed cache is a list of candidates, not a list of approved posts.

---

## Scaling, bottlenecks & failures

| What breaks first | Why | Fix |
|---|---|---|
| **Fan-out workers lag** | Big account posts, or evening peak | Hybrid fan-out; autoscale on Kafka lag; prioritise active followers |
| **Feed cache memory** | 300M users × 500 IDs | Store IDs only; cap length; skip inactive users; shard Redis by `user_id` ([sharding & partitioning](../../../basics/04-databases/05-sharding-and-partitioning.md)) |
| **Hydration fan-in** | 20 posts × (post + author + counts) per request | Multi-get batches, post/user caches with high hit ratios ([caching](../../../basics/06-building-blocks/03-caching.md)) |
| **Social graph reads** | "Followers of X" for every post | Read replicas, cache follower lists, page through large lists |
| **Hot celebrity post** | Millions of reads/likes on one key | Replicated hot keys, local caches, sharded counters |
| **Redis node dies** | Lose some users' feed caches | Replicas for failover; worst case rebuild on read (it's derived data) |
| **Kafka backlog** | Downstream slow | Queue absorbs it; feeds are slightly staler, nothing lost |
| **Posts DB shard hot** | Sharding by author puts celeb on one shard | Shard posts by `post_id`; keep author index separate |

**Graceful degradation:** if ranking is slow, fall back to chronological. If the feed cache is unavailable, serve a pull-based feed with fewer authors, or a "popular now" feed — something is better than an error.

---

## Trade-offs summary

| Decision | Chosen | Gave up |
|---|---|---|
| Fan-out | Hybrid: push for most, pull for celebrities | Simplicity; read path now has a merge step |
| Feed content | Store post IDs only, hydrate on read | Single-lookup reads; hydration adds fan-in |
| Consistency | Eventual for followers, immediate for author | Instant global visibility of new posts |
| Feed length | Cap ~500 cached IDs | Deep scrolling is slower (falls back to pull) |
| Inactive users | No fan-out; rebuild on return | Their first load after a break is slower |
| Pagination | Cursor-based | Jumping to "page 37" |
| Deletes / privacy | Filtered at read time | Slightly more work per read |
| Architecture | CQRS: posts DB → async → feed cache | Two models to keep in sync; lag |

---

## Interview checklist

- Clarify: follow model (one-way vs friends), chronological vs ranked, media, scale, celebrity accounts
- Show the read:write ratio and how **fan-out multiplies writes**
- Explain **push vs pull**, then land on the **hybrid** with a follower-count threshold
- Feed = Redis sorted set of **post IDs**, capped, per user; hydrate on read
- Posts DB is the source of truth; the feed cache is a **rebuildable read model** (CQRS)
- **Cursor pagination**, not offset
- Async fan-out via Kafka + workers; author sees own post immediately
- Hot keys: celebrity timelines, counters → replication, local cache, sharded counters
- Skip inactive users; deletes/blocks filtered at hydration
- Where ranking plugs in (candidates → score → top N); fallback to chronological
