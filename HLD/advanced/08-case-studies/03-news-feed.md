# Design: News Feed

## Brief

**We're building a Twitter/Instagram-style home feed that shows each user recent posts from the people they follow — the core challenge is assembling a personalized, ranked list in milliseconds when one post may need to reach millions of followers.**

Every feed is different, and every feed is read far more often than it's written. The big decision is *when* to do the work of combining posts: at **write time** (push each new post into followers' feeds) or at **read time** (pull and merge posts from everyone you follow when you open the app). Each breaks down at a different extreme — so real systems use a **hybrid**.

Around that core sit a feed cache, a ranking step, cursor-based pagination for infinite scroll, and a CDN that serves all the images and videos.

---

## Requirements

### Functional

- Users can create posts (text + images/video).
- Users follow other users (one-way, like Twitter/Instagram).
- **Home feed**: posts from followed accounts, newest or ranked, with infinite scroll.
- Like and comment counts shown on each post.

### Non-functional

- **Fast feed load**: p99 < 300 ms for the first page.
- **High availability** over strict consistency — a post appearing a few seconds late is fine. See [CAP Theorem](../../basics/05-distributed-systems-theory/01-cap-theorem.md).
- **Read-heavy**: far more feed reads than posts.
- Scale: 300M DAU, some accounts with 100M+ followers.

### Out of scope

- Ads insertion, detailed ML ranking models, search, DMs, stories.
- Content moderation pipeline (mention as a hook in the write path).

---

## Back-of-the-envelope estimates

Assumptions: **300M DAU**, each opens the feed **10 times/day**, **10%** of DAU post once a day, average **200 follows** per user, post metadata **1 KB**, 20% of posts have a ~500 KB image.

```
Feed reads:     300M × 10 ÷ 86,400           ≈ 35,000 reads/s   (peak ~100K/s)
Posts:          300M × 10% ÷ 86,400          ≈ 350 posts/s      (peak ~1,000/s)

Fan-out writes (push model, avg 200 followers):
                350 posts/s × 200            = 70,000 feed inserts/s
                (one celebrity post with 50M followers = 50M inserts on its own!)

Post metadata:  30M posts/day × 1 KB         = 30 GB/day  ≈ 11 TB/year
Media:          30M × 20% × 500 KB           = 3 TB/day   ≈ 1 PB/year  → object storage + CDN

Feed cache:     keep top 500 post IDs per active user, 8 bytes each
                300M × 500 × 8 B             ≈ 1.2 TB of Redis (plus overhead ~2–3 TB)

Media egress:   100K reads/s × ~10 images seen × 200 KB (resized) — huge → CDN must absorb it
```

The key insight from the numbers: **fan-out cost is dominated by a tiny number of high-follower accounts.**

---

## API design

```
POST /v1/posts
  body: { text, media_ids: [...] }
  201:  { post_id, created_at }

POST /v1/media           → { media_id, upload_url }   -- pre-signed URL, client uploads directly

GET  /v1/feed?cursor=<opaque>&limit=20
  200: { posts: [ { post_id, author, text, media: [cdn_urls], like_count, created_at } ],
         next_cursor: "eyJ0cyI6..." }

POST   /v1/users/{id}/follow
DELETE /v1/users/{id}/follow
POST   /v1/posts/{id}/like
```

---

## Data model

```
posts                     -- Cassandra/DynamoDB, partitioned by author
  PRIMARY KEY (author_id, post_id)          -- post_id is time-sortable (Snowflake ID)
  text, media_ids, created_at, visibility

follows                   -- two tables, one per direction
  followers: PRIMARY KEY (followee_id, follower_id)   -- "who follows X" (for fan-out)
  following: PRIMARY KEY (follower_id, followee_id)   -- "who does X follow" (for pull)

users                     -- SQL
  user_id, name, avatar_url, follower_count, is_celebrity

feed_cache                -- Redis sorted set per user
  feed:{user_id} → ZSET { post_id : score(created_at) }   capped at ~500 entries

post_counters             -- Redis + periodic flush
  likes:{post_id}, comments:{post_id}
```

**Why these choices?** Posts are written once and read by key — a wide-column store partitions them by `author_id` and keeps each author's posts sorted by time, which is exactly the "latest posts by X" query the pull path needs. The follow graph is stored **twice**, once per direction, because both lookups are hot ([denormalization](../../basics/04-databases/06-normalization-vs-denormalization.md) on purpose). Feeds live in **Redis sorted sets** because "top N by score, starting after cursor" is a native `ZREVRANGEBYSCORE`.

**Snowflake-style IDs** (timestamp + machine + sequence) are sortable by time, so `post_id` doubles as the ordering key and the cursor.

---

## High-level design

```
                    ┌──────────┐            ┌─────────────────────────┐
     images/video ◄─│   CDN    │◄───────────│  Object storage (S3)    │
                    └──────────┘            └────────────▲────────────┘
                                                         │ upload (pre-signed)
 ┌────────┐  POST /posts   ┌─────────────┐               │
 │ Client │───────────────►│ API Gateway │───────────────┘
 └───┬────┘                └──────┬──────┘
     │ GET /feed                  │
     │                ┌───────────┴──────────────┐
     │                ▼                          ▼
     │        ┌───────────────┐          ┌───────────────┐   1. store    ┌──────────────┐
     └───────►│ Feed Service  │          │ Post Service  │──────────────►│ Posts DB     │
              └──┬─────┬──────┘          └───────┬───────┘               └──────────────┘
                 │     │                         │ 2. "post_created"
     a. read     │     │ c. merge celeb          ▼
     feed cache  │     │    posts         ┌──────────────┐
                 ▼     │                  │    Kafka     │
         ┌────────────┐│                  └──────┬───────┘
         │ Feed cache ││                         │ 3. consume
         │ (Redis     ││                         ▼
         │ ZSET/user) │◄─── 5. ZADD ──── ┌────────────────┐  4. get followers ┌──────────────┐
         └────────────┘│                 │ Fan-out workers│──────────────────►│ Follow graph │
                       │                 └────────────────┘                   └──────────────┘
                       ▼
               ┌──────────────┐   d. rank + hydrate (post bodies, authors, counts)
               │ Ranking /    │
               │ Hydration    │
               └──────────────┘
```

**Write flow (post)**

1. Client uploads media directly to object storage via a pre-signed URL ([Object Storage](../../basics/06-building-blocks/06-object-storage.md)), then calls `POST /posts` with the `media_ids`.
2. Post Service saves the post and publishes `post_created` to Kafka. The user gets `201` immediately.
3. Fan-out workers consume the event.
4. If the author is a **normal user**, fetch their followers (in pages).
5. For each **active** follower, `ZADD feed:{follower} post_id` and trim to 500. Inactive users are skipped — their feed is rebuilt on next login.
6. If the author is a **celebrity**, skip fan-out entirely.

**Read flow (feed)**

- a. Feed Service reads post IDs from `feed:{user}` (pre-computed pushes).
- b. It looks up which celebrities the user follows (usually a short list).
- c. It pulls the latest posts from each celebrity's timeline (heavily cached) and merges them in.
- d. The ranking step orders the candidates; hydration fetches post bodies, author info, and counts in batch (multi-get from cache).
- e. Return a page of 20 with `next_cursor`. Media URLs point to the CDN.

---

## Deep dives

### 1. Fan-out on write vs on read vs hybrid

| | **Fan-out on write (push)** | **Fan-out on read (pull)** | **Hybrid** |
|---|---|---|---|
| Work happens | When a post is created | When a feed is opened | Push for most, pull for celebrities |
| Feed read cost | O(1) — read one list | O(follows) — query + merge many timelines | O(1) + O(celebs followed) |
| Write cost | O(followers) per post | O(1) | Bounded per post |
| Celebrity with 50M followers | 50M writes, minutes of lag | No problem | No problem |
| User following 5,000 accounts | No problem | 5,000 lookups per refresh | No problem |
| Wasted work | Pushing to users who never log in | None | Skip inactive users |

```
Hybrid at read time for Alice (follows 300 normal users + 3 celebrities):

  feed:{alice} (pushed)  ─┐
                          ├─► merge by score ─► rank ─► top 20
  celeb A latest 50  ─────┤
  celeb B latest 50  ─────┤   (each celebrity timeline is cached — millions of
  celeb C latest 50  ─────┘    readers share the same cached list)
```

Define "celebrity" by a threshold (e.g. > 100K followers) and store it as a flag. Users crossing the threshold just switch modes; old pushed entries age out naturally.

### 2. Feed cache

The feed cache is a **pre-computed view**, not the source of truth. If it's lost, rebuild it by pulling from followees' timelines (the same code path as fan-out on read). That's what makes it safe to keep only **active users** in memory and cap each feed at a few hundred IDs — nobody scrolls past that, and deep scrolls can fall back to the pull path.

Store **IDs only**, not full posts. A post shown in 10M feeds is stored once in the post cache; feeds just reference it. That also means an edit or delete is a single update, not 10M. See [Caching](../../basics/06-building-blocks/03-caching.md).

Hot celebrity posts get extreme read traffic on the post cache and counter keys — replicate hot keys or add a local in-process cache. See [Hot Keys](../07-multi-region-and-scale/04-hot-keys-and-hot-partitions.md).

### 3. Ranking (high level)

Chronological is the simplest; most products rank. A typical two-stage pipeline:

```
Candidates (~500 from cache + celebs)
      │
      ▼
Lightweight filter  — remove seen, blocked, muted, deleted
      │
      ▼
Scoring model       — p(like), p(comment), p(dwell) from features:
                      affinity to author, post age, media type, engagement so far
      │
      ▼
Re-rank / diversity — don't show 5 posts in a row from one author; mix formats
      │
      ▼
Top 20 → client
```

Features (affinity scores, engagement counts) are pre-computed by offline/stream jobs and read from a feature store. Ranking adds latency, so cache the ranked result for a short window and rank only the first page or two eagerly.

### 4. Pagination with cursors, and media via CDN

**Why not `OFFSET`?** New posts arrive at the top while you scroll. With `?page=2`, everything shifts down and you see duplicates or skip posts. Offset queries also get slower the deeper you go.

**Cursor pagination** says "give me items after *this* one":

```
Page 1: GET /feed?limit=20            → posts with scores 1700 ... 1681, next_cursor = enc(score=1681, id=p93)
Page 2: GET /feed?cursor=<that>       → ZREVRANGEBYSCORE feed:{u} (1681 -inf LIMIT 0 20
                                        (ties broken by post_id)
```

New posts arriving at the top don't affect page 2. The cursor is **opaque** (base64 JSON) so you can change its contents later. For ranked feeds, the cursor encodes a ranking session ID plus position so the order stays stable while scrolling.

**Media.** Posts store only `media_ids`. An async job creates resized variants (thumbnail, 480p, 1080p, WebP/AVIF) and the client picks one by screen size. All media is served from the [CDN](../../basics/06-building-blocks/04-cdn.md) with long cache TTLs (media is immutable — a new edit gets a new URL). The CDN absorbs the overwhelming majority of bytes; the feed API itself only returns small JSON.

---

## Bottlenecks and trade-offs

| Problem | Fix | Trade-off |
|---|---|---|
| Celebrity post → millions of writes | Hybrid: pull celebrity posts at read time | More complex read path; read merges cost a little latency |
| Fan-out to users who never log in | Push only to recently active users | First feed load for returning users is slower (rebuild) |
| Feed cache memory | Store IDs only, cap at ~500, active users only | Deep scroll falls back to slower pull path |
| Offset pagination duplicates/skips | Cursor-based pagination | Can't jump to "page 50" |
| Like counts on viral posts | Sharded counters in Redis, flushed periodically | Counts are approximate for a few seconds |
| Ranking latency | Pre-computed features, cache first page | Feed slightly less fresh |
| Fan-out backlog during spikes | Kafka buffers, autoscale workers | Posts appear in feeds with seconds of delay. See [Backpressure](../04-event-driven-architecture/05-backpressure.md) |
| Media bandwidth | CDN + multiple resolutions | Storage multiplied by number of variants |

---

## Interview tips

- State the **read:write ratio** first, then present **push vs pull** with a table — and arrive at **hybrid** because of celebrities. This is the heart of the question.
- Interviewers probe: "What about Taylor Swift?", "What about a user following 10K accounts?", "What if the cache dies?"
- Say clearly that the feed cache holds **IDs**, and posts are hydrated separately.
- Use **cursors**, not offsets, and explain why.
- Common mistakes: synchronous fan-out inside the `POST` request, storing full post copies in every feed, forgetting media/CDN, pretending ranking is trivial (keep it high level but structured).
- Mention [CQRS](../04-event-driven-architecture/03-cqrs.md) as a framing: the feed is a read model built asynchronously from the write model (posts + follows).
