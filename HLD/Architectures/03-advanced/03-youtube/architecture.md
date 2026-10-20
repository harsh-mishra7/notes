# YouTube / Netflix (Video Streaming) — Architecture

## Brief

**A video platform takes a large uploaded file, converts it into many smaller, device-friendly versions, and streams them to millions of viewers from servers close to them.**

Two very different halves: the **upload & processing pipeline** (write path — slow, heavy, asynchronous) and the **playback path** (read path — must start in about a second and never stall). Almost every byte a viewer watches comes from a [CDN](../../../basics/06-building-blocks/04-cdn.md), not from the origin.

---

## The analogy that makes it click

**It's a newspaper printing and delivery operation.**

- A journalist hands in one big manuscript (the raw upload).
- The printing plant (transcoding farm) produces several editions: a broadsheet, a tabloid, a pocket edition, a large-print edition (1080p, 720p, 480p, 240p…). Each is cut into numbered pages (segments).
- The editions are trucked to local newsstands in every city (CDN edges), so readers never travel to the printing plant.
- A reader on a bumpy bus switches to the pocket edition at page 12, and back to the broadsheet at page 20 once seated — without restarting the story. That's **adaptive bitrate streaming**.
- The front desk (API + metadata DB) only answers "what papers exist, and where's the table of contents?" It never carries the paper itself.

---

## Requirements

### Functional

| Requirement | Notes |
|---|---|
| Upload a video | Large files (up to many GB), resumable |
| Process the video | Transcode to multiple resolutions/codecs, generate thumbnails |
| Watch a video | Smooth playback on phones, TVs, browsers; seek anywhere |
| Video metadata | Title, description, channel, view count, likes |
| Search & recommendations | Mentioned, mostly out of scope |
| Comments, subscriptions | Out of scope (standard CRUD) |

### Non-functional

| Requirement | Target |
|---|---|
| **Playback start time** | < ~2 s to first frame |
| **Rebuffering** | As close to zero as possible — the top quality metric |
| **Availability** | Playback 99.99%; upload can tolerate brief degradation |
| **Durability** | Never lose an uploaded original |
| **Scale** | Hundreds of millions of daily viewers, global |
| **Upload → watchable** | Minutes, not hours (low resolutions first) |
| **Cost** | Bandwidth and storage dominate — design for cost efficiency |

Read:write ratio is extreme — a video is uploaded once and watched thousands to billions of times.

---

## Back-of-the-envelope estimation

Assumptions (estimates for an interview, not real company figures — except that "about 500 hours uploaded per minute" is a widely reported YouTube figure):

- **500M daily active viewers**, each watching **~40 min/day**
- Average streaming bitrate **~3 Mbps** (mix of mobile 480p and TV 1080p)
- **500 hours of video uploaded per minute**
- Stored size per hour of video: original **~2 GB** + all transcoded renditions **~2 GB** ≈ **4 GB**

**Playback bandwidth (the big number)**

```
Viewing minutes/day   = 500M × 40 min           = 20B min/day
Average concurrent    = 20B / 1,440 min/day     ≈ 14M concurrent streams
Average egress        = 14M × 3 Mbps            ≈ 42 Tbps
Peak (≈2–3× average)                            ≈ 100 Tbps
```

No origin can serve that — this is why the CDN is mandatory, and why big platforms place cache servers inside ISPs (e.g. Netflix Open Connect, Google Global Cache).

**Metadata QPS**

```
Video starts/day ≈ 500M users × 6 videos = 3B → 3B / 86,400 ≈ 35k starts/s avg, ~100k/s peak
Each start = 1 metadata call + 1 manifest fetch (+ thumbnails, recs)
→ ~100k–300k API QPS at peak — heavily cacheable
```

**Upload & storage**

```
500 h/min × 60 × 24          = 720,000 hours of video/day
× 4 GB per hour               ≈ 2.9 PB/day of new storage
× 365                         ≈ ~1 EB/year (before object-storage replication/erasure coding)
```

**Transcoding compute**

```
Assume ~10 CPU-hours to encode 1 hour of video into the full ladder
720,000 × 10 = 7.2M CPU-hours/day ÷ 24 ≈ 300,000 CPU cores busy around the clock
```

Takeaways: **egress bandwidth** and **storage** are the cost drivers; **transcoding** is the largest compute job; metadata QPS is modest by comparison.

---

## API design

**1. Start an upload** (returns a pre-signed, resumable upload URL — bytes go straight to object storage, not through app servers)

```http
POST /v1/videos
{ "title": "My trip to Iceland", "description": "...", "visibility": "public",
  "file_size": 4294967296, "content_type": "video/mp4" }

→ 201 Created
{ "video_id": "v_8f3k2", "upload_url": "https://upload.example.com/v_8f3k2?sig=...",
  "chunk_size": 8388608, "status": "UPLOADING" }
```

**2. Upload chunks** (resumable — retry any chunk safely; see [idempotency & retries](../../../basics/05-distributed-systems-theory/04-idempotency-retries-timeouts.md))

```http
PUT https://upload.example.com/v_8f3k2?sig=...
Content-Range: bytes 0-8388607/4294967296
<bytes>
→ 308 Resume Incomplete   Range: bytes=0-8388607

# After a dropped connection, ask what the server has:
PUT ...  Content-Range: bytes */4294967296
→ 308   Range: bytes=0-134217727    (resume from 134217728)
```

**3. Complete & check status**

```http
POST /v1/videos/v_8f3k2/complete
→ 202 Accepted { "status": "PROCESSING" }

GET /v1/videos/v_8f3k2
→ { "video_id": "v_8f3k2", "status": "READY", "duration_s": 742,
    "thumbnails": ["https://cdn.example.com/t/v_8f3k2/1.jpg"],
    "manifest_url": "https://cdn.example.com/v/v_8f3k2/master.m3u8" }
```

**4. Playback** — the player fetches the manifest from the CDN, then segments, all over plain HTTP GET:

```
GET https://cdn.example.com/v/v_8f3k2/master.m3u8
GET https://cdn.example.com/v/v_8f3k2/720p/seg_00042.m4s
```

**5. View events** (batched, fire-and-forget)

```http
POST /v1/events
[{ "video_id": "v_8f3k2", "type": "heartbeat", "position_s": 120, "bitrate": 3000 }]
```

---

## Data model

| Data | Store | Why |
|---|---|---|
| Users, channels, subscriptions | **SQL** (sharded by user_id) | Relational, transactional, modest size |
| Video metadata | **SQL or wide-column NoSQL**, sharded by video_id, + [cache](../../../basics/06-building-blocks/03-caching.md) | Read-heavy; key lookups by video_id. See [SQL vs NoSQL](../../../basics/04-databases/01-sql-vs-nosql.md) |
| Original uploads | **[Object storage](../../../basics/06-building-blocks/06-object-storage.md)** (cold tier after processing) | Huge blobs, cheap, durable |
| Transcoded segments + manifests | **Object storage** as CDN origin | Immutable files, served over HTTP |
| Transcode job state | Queue + small job DB | Track per-task progress, retries |
| View counts | Counter store (Redis/wide-column) fed by stream processing | Very high write rate; approximate OK |
| Watch history / analytics | Columnar warehouse | Large scans. See [row vs columnar](../../../advanced/03-storage-internals/04-row-vs-columnar-storage.md) |
| Search index | Search engine | See [inverted index](../../../advanced/03-storage-internals/05-search-engines-and-inverted-index.md) |

```sql
videos (
  video_id       VARCHAR PRIMARY KEY,
  channel_id     BIGINT,
  title          TEXT,
  description    TEXT,
  status         ENUM('UPLOADING','PROCESSING','READY','FAILED','BLOCKED'),
  duration_s     INT,
  original_key   TEXT,             -- object storage key of raw upload
  manifest_path  TEXT,             -- e.g. v/v_8f3k2/master.m3u8
  created_at     TIMESTAMP
)

video_renditions (
  video_id   VARCHAR,
  rendition  VARCHAR,              -- '1080p_h264', '720p_av1', ...
  bitrate    INT,
  status     ENUM('PENDING','DONE','FAILED'),
  PRIMARY KEY (video_id, rendition)
)
```

Object storage layout (immutable paths, so CDN caching is trivial):

```
originals/v_8f3k2/source.mp4
v/v_8f3k2/master.m3u8
v/v_8f3k2/720p/index.m3u8
v/v_8f3k2/720p/seg_00000.m4s ... seg_00185.m4s
```

---

## High-level architecture

```
                               UPLOAD / PROCESSING PATH
 ┌─────────┐  1. create   ┌──────────────┐        ┌──────────────────┐
 │ Creator │────────────► │ LB + API     │──────► │ Metadata DB      │
 │ client  │              │ servers      │        │ (+ cache)        │
 └────┬────┘              └──────┬───────┘        └────────▲─────────┘
      │ 2. chunks via            │ 4. "upload complete"    │ 8. status READY,
      │   pre-signed URL         ▼                         │    manifest path
      │                   ┌──────────────┐                 │
      └─────────────────► │ Object store │                 │
                          │ (originals)  │                 │
                          └──────┬───────┘                 │
                                 │ 3. event                │
                                 ▼                         │
                     ┌──────────────────────┐   ┌──────────┴──────────┐
                     │ Message queue        │──►│ Processing          │
                     │ (transcode jobs)     │   │ orchestrator (DAG)  │
                     └──────────────────────┘   └──────────┬──────────┘
                                                5. split into tasks
                       ┌─────────────┬──────────────┬──────┴───────┐
                       ▼             ▼              ▼              ▼
                  [ Transcode ] [ Transcode ]  [ Thumbnails ]  [ Moderation /
                  [ workers   ] [ workers   ]  [            ]  [ copyright   ]
                       │ 6. segments + manifests
                       ▼
                ┌───────────────────────┐
                │ Object store (origin) │◄──── 7. CDN pulls on miss
                │ segments, manifests   │
                └───────────────────────┘

                                  PLAYBACK PATH
 ┌────────┐  a. GET /videos/{id}  ┌──────────────┐   ┌────────────────┐
 │ Viewer │─────────────────────► │ LB + API     │──►│ Metadata cache │
 │ player │                       └──────────────┘   │ → Metadata DB  │
 │        │  b. manifest + segments                  └────────────────┘
 │        │◄───────────────────── ┌──────────────┐   miss  ┌────────────────┐
 │        │                       │ CDN edge     │───────► │ Regional shield│──► Origin
 │        │  c. view heartbeats   │ (ISP / PoP)  │         │ cache          │
 │        │──────────────┐        └──────────────┘         └────────────────┘
 └────────┘              ▼
                ┌────────────────┐    ┌──────────────────┐   ┌───────────────┐
                │ Event ingest   │──► │ Stream processor │──►│ View counts,  │
                │ (queue/log)    │    │                  │   │ analytics, recs│
                └────────────────┘    └──────────────────┘   └───────────────┘
```

### Flow 1 — Upload

1. Client calls `POST /videos`; API writes a row with `status=UPLOADING` and returns a **pre-signed URL**.
2. Client uploads chunks directly to object storage — app servers never touch the bytes. Failed chunks are retried; the upload resumes from the last confirmed offset.
3. On completion, object storage (or the client via `/complete`) emits an event onto a [message queue](../../../basics/06-building-blocks/05-message-queues.md).
4. API flips status to `PROCESSING`.

### Flow 2 — Processing

5. The orchestrator builds a **task DAG**: validate → split into GOP-aligned chunks → transcode each chunk × each rendition (in parallel) → package into HLS/DASH segments → write manifests → thumbnails → moderation/copyright checks.
6. Workers pull tasks from the queue, write output segments to object storage, and mark tasks done (idempotently — a retried task overwrites the same output path).
7. When the low renditions (e.g. 360p, 720p) are done, the video can go `READY`; higher ones (4K, AV1) are added later and the master manifest is updated.
8. Status and manifest path are written to the metadata DB; the cache entry is invalidated; subscribers may be notified.

This is a long-running multi-step workflow — model it as a [saga](../../../advanced/02-distributed-transactions/02-saga-pattern.md)-style state machine with retries per step and a `FAILED` terminal state.

### Flow 3 — Playback

a. Player calls `GET /videos/{id}` → metadata (mostly from cache) + manifest URL + signed CDN token.
b. Player fetches the **master manifest** from the CDN, picks a starting rendition, then fetches segments one by one. On a CDN miss, the edge asks a regional shield cache, which asks the origin.
c. Player continuously measures throughput and buffer, switching renditions per segment (adaptive bitrate — see deep dive).
d. Player sends periodic heartbeats; a [stream processor](../../../advanced/04-event-driven-architecture/04-stream-processing.md) aggregates them into view counts and watch history.

---

## Deep dives

### 1. Adaptive bitrate streaming (HLS / DASH)

*No separate note exists in the repo for this — explained here.*

**The problem:** a single 1080p file at 5 Mbps stalls on a 2 Mbps phone connection, and a single 480p file looks awful on a TV. Network speed also changes *during* playback (walking into an elevator).

**The idea:** encode the video at several quality levels (a **bitrate ladder**), cut every version into small **segments** (2–6 s each) aligned at the same timestamps, and publish a **manifest** listing them. The **player** — not the server — picks which quality to fetch for each next segment, based on measured bandwidth and how full its buffer is.

```
Bitrate ladder (example)          Every rendition cut at the same boundaries:

 1080p  5.0 Mbps                  1080p │ s0 │ s1 │ s2 │ s3 │ s4 │ s5 │
  720p  3.0 Mbps                   720p │ s0 │ s1 │ s2 │ s3 │ s4 │ s5 │
  480p  1.2 Mbps                   480p │ s0 │ s1 │ s2 │ s3 │ s4 │ s5 │
  240p  0.4 Mbps                   240p │ s0 │ s1 │ s2 │ s3 │ s4 │ s5 │
                                        0s   4s   8s   12s  16s  20s

What the player actually plays on a train:
   480p s0 → 720p s1 → 1080p s2 → 1080p s3 → 240p s4 (tunnel) → 480p s5
```

Because segment boundaries line up (each segment starts with a keyframe), the player can switch quality at any boundary without a glitch.

**Manifests.** HLS uses `.m3u8` playlists; a master playlist lists the renditions, and each rendition's playlist lists its segments:

```
# master.m3u8
#EXTM3U
#EXT-X-STREAM-INF:BANDWIDTH=5000000,RESOLUTION=1920x1080
1080p/index.m3u8
#EXT-X-STREAM-INF:BANDWIDTH=3000000,RESOLUTION=1280x720
720p/index.m3u8
#EXT-X-STREAM-INF:BANDWIDTH=1200000,RESOLUTION=854x480
480p/index.m3u8

# 720p/index.m3u8
#EXTM3U
#EXT-X-TARGETDURATION:4
#EXTINF:4.0,
seg_00000.m4s
#EXTINF:4.0,
seg_00001.m4s
...
#EXT-X-ENDLIST
```

| | **HLS** | **MPEG-DASH** |
|---|---|---|
| Origin | Apple | MPEG / ISO standard |
| Manifest | `.m3u8` text playlists | `.mpd` XML |
| Segment format | MPEG-TS or fragmented MP4 (CMAF) | Fragmented MP4 (CMAF), others |
| Codec support | Codec-agnostic in modern versions | Codec-agnostic |
| Where it's required | Native on Apple devices/Safari | Widely used on Android, smart TVs, browsers via JS players |

Modern practice: encode once into **CMAF** (fragmented MP4) segments and generate both an HLS and a DASH manifest pointing at the same files — no duplicate storage.

**Player ABR logic (simplified):**

| Approach | Rule | Weakness |
|---|---|---|
| Throughput-based | Pick highest bitrate < ~80% of measured download speed | Jumpy on noisy networks |
| Buffer-based | Low buffer → drop quality; full buffer → raise it | Slow to ramp up at start |
| **Hybrid** ✅ | Use both (most production players) | More tuning |

Start-up trick: begin with a low/mid rendition so the first segment arrives fast, then ramp up.

**Why it's great for the system design:** everything is **plain HTTP GETs of small immutable files**, so standard CDNs and HTTP caches work perfectly, and a seek is just "fetch segment #N."

### 2. The transcoding pipeline

Encoding a 2-hour 4K video sequentially into 8 renditions could take many hours. Options:

| Option | How | Pros | Cons |
|---|---|---|---|
| One worker per video | Encode whole file, all renditions | Simple | Very slow for long videos; one crash = start over |
| One worker per rendition | Parallel across renditions | Faster | Still bound by the longest rendition |
| **Chunked parallel encoding** ✅ | Split at keyframes into ~10–60 s chunks; encode chunk × rendition in parallel; stitch | Minutes for long videos; retry just one chunk | Orchestration complexity; chunk-boundary quality tuning |

Other pipeline decisions:
- **Priority queues:** popular channels / short videos first; low resolutions before 4K so the video is watchable quickly.
- **Codec strategy:** H.264 for universal compatibility on every video; newer codecs (VP9, AV1, HEVC) that save meaningful bandwidth at the same quality are worth the extra encode cost **only for videos that get views** — encode them lazily once a video crosses a popularity threshold.
- **Backlog:** spikes in uploads grow the queue; autoscale workers on queue depth and apply [backpressure](../../../advanced/04-event-driven-architecture/05-backpressure.md) (deprioritise, not drop).
- **Idempotent tasks:** output path is deterministic (`v/{id}/{rendition}/seg_N`), so a retried task simply overwrites.

### 3. CDN strategy and the long tail

Video popularity is extremely skewed: a small fraction of videos gets most views, while a huge long tail is rarely watched.

| Content | Strategy |
|---|---|
| Viral / new from big channels | **Pre-push** (proactively fill edges) in regions where it's predicted to be popular |
| Popular | Cached at edges on demand (pull CDN), long TTL — segments are immutable |
| Long tail | Served from regional shield caches or origin; not worth edge space |
| Very old, never watched | Move renditions to cheaper storage tier; even re-transcode on demand |

**Tiered caching** (edge → regional shield → origin) means a cold video is fetched from origin once per region, not once per edge. Placing caches **inside ISP networks** keeps traffic off the expensive internet backbone. Segment URLs are signed (short-lived tokens) so they can't be hot-linked freely.

### 4. Metadata, view counts and viral videos

- **Metadata reads** dominate API traffic; cache video documents in Redis/Memcached by `video_id` with invalidation on update ([caching](../../../basics/06-building-blocks/03-caching.md)). Shard the DB by `video_id` ([sharding](../../../basics/04-databases/05-sharding-and-partitioning.md)).
- **View counts**: a viral video can receive tens of thousands of views per second — `UPDATE videos SET views = views + 1` on one row would melt that shard (a [hot key](../../../advanced/07-multi-region-and-scale/04-hot-keys-and-hot-partitions.md)).

| Option | Pros | Cons |
|---|---|---|
| DB increment per view | Exact | Hot row, lock contention ❌ |
| Sharded counters (N sub-counters summed on read) | Spreads writes | Read cost; still a DB write per view |
| **Stream aggregation** ✅ | Events → Kafka → windowed counts per video every few seconds → one write | Count lags by seconds; dedupe/fraud filtering fits naturally here |

### 5. Upload reliability

- **Resumable chunked uploads** with pre-signed URLs: a dropped connection on a 4 GB upload resumes, not restarts.
- **Idempotent `complete`** call: a retried "complete" must not enqueue two pipelines — key the job on `video_id` ([idempotency](../../../basics/05-distributed-systems-theory/04-idempotency-retries-timeouts.md)).
- Validate the file (format, duration, malware) before spending transcode compute.
- Keep the original forever (or long-term in cold storage) — codecs improve and you may re-encode later.

---

## Scaling, bottlenecks & failures

| What breaks first | Why | Handling |
|---|---|---|
| **Egress bandwidth / cost** | Tbps of video | CDN + ISP-embedded caches, efficient codecs for popular content, ABR caps on mobile data |
| **Transcode backlog** | Upload spikes, 4K content | Autoscaling workers, priority queues, chunked parallel encoding, spot instances for batch work |
| **Origin overload on viral video** | Many edges miss at once | Shield tier collapses requests (one fetch per region); pre-warm edges |
| **Metadata hot keys** | Viral video page | Cache with replicas; local in-process cache for top items |
| **CDN PoP failure** | Edge outage | DNS/anycast steer to next PoP; multi-CDN for big platforms |
| **Region failure** | Cloud region down | Metadata [geo-replicated](../../../advanced/07-multi-region-and-scale/01-geo-replication.md); object storage replicated cross-region; uploads redirect to another region |
| **Worker crash mid-task** | Spot reclaim, OOM | Queue visibility timeout → task re-delivered; idempotent outputs |
| **Poison video** | Corrupt file crashes encoders | Retry limit → dead-letter queue → `FAILED` status |
| **API tier** | Traffic spikes | Stateless servers behind a [load balancer](../../../basics/06-building-blocks/01-load-balancer.md), autoscale |

**Latency vs throughput:** playback start is a *latency* problem (small first segment, nearby edge, low starting bitrate); sustained playback is a *throughput* problem (bandwidth per stream). See [latency vs throughput](../../../basics/03-core-scalability-concepts/02-latency-vs-throughput.md).

---

## Trade-offs summary

| Decision | Chosen | Gave up |
|---|---|---|
| Upload path | Direct to object storage via pre-signed URL | Some control/visibility in app servers |
| Processing | Async queue + chunked parallel transcoding | Video not instantly watchable; orchestration complexity |
| Streaming protocol | HTTP-based ABR (HLS/DASH, CMAF) | A few seconds of extra latency vs custom real-time protocols (fine for VOD) |
| Renditions | Full ladder in H.264, advanced codecs only for popular videos | Storage/compute savings on long tail vs best quality everywhere |
| Delivery | CDN with tiered caching, pre-push for hot content | Cost and complexity of CDN management; long tail hits origin |
| View counts | Stream-aggregated, approximate, delayed | Exact real-time counts |
| Metadata | Sharded DB + cache | Cross-shard queries (e.g. global sorting) go to search/analytics systems |
| Originals | Kept in cold storage | Storage cost, in exchange for re-encode flexibility |

---

## Interview checklist

- Split the problem: **upload/processing (write)** vs **playback (read)**; read:write is enormous.
- Do the bandwidth math — it shows why the **CDN** is the core of the design.
- Uploads go **directly to object storage** via **pre-signed, resumable** URLs.
- **Queue → orchestrator → transcode workers**; chunk at keyframes for parallelism; low resolutions first.
- Explain **adaptive bitrate streaming**: bitrate ladder, aligned segments, manifest, player-driven switching; HLS vs DASH; CMAF.
- Segments are **immutable files** → long CDN TTLs; **tiered caching**; pre-push viral content; long tail from origin.
- Metadata in sharded DB + cache; view counts via **stream aggregation**, not row increments.
- Failure handling: retries with idempotent outputs, DLQ for poison videos, multi-region object storage.
- Cost levers: codecs for popular videos only, storage tiering, ISP caches.
