# Dropbox / Google Drive (File Sync) — Architecture

## Brief

**A file sync service keeps the same folder identical across all of a user's devices and the cloud, and lets them share files with others.**

The trick that makes it efficient: files are split into **blocks** identified by their content hash. Only blocks that changed are uploaded, identical blocks are stored once, and a separate **metadata service** records which blocks make up which version of which file. Devices learn about changes through a per-user change log and a push notification.

---

## The analogy that makes it click

**It's a LEGO warehouse with a catalogue.**

- Every file is a LEGO model. You don't ship the whole model — you break it into standard bricks (blocks), and each brick has a serial number based on its exact shape (content hash).
- The **warehouse** (block storage) keeps one copy of each unique brick. If a thousand people build the same model, the bricks are stored once.
- The **catalogue** (metadata DB) says "Model `report.docx`, version 7 = bricks #a1, #f9, #33 in this order."
- When you edit one page, only one brick changes. You send that single new brick and a new catalogue entry.
- Your other devices subscribe to the catalogue's **change log**. When a new entry appears, they look at the brick list, fetch only the bricks they don't already have, and rebuild the model.
- If two people edit the same model offline, the catalogue keeps both — one is saved as a "conflicted copy."

---

## Requirements

### Functional

| Requirement | Notes |
|---|---|
| Upload / download files | Any size, up to tens of GB |
| Automatic sync | Changes on one device appear on all others |
| Offline edits | Edit offline, sync when back online |
| Version history | Restore older versions; recover deleted files (e.g. 30 days) |
| Sharing | Share files/folders with users or via link, with permissions |
| Folder ops | Create, rename, move, delete |

### Non-functional

| Requirement | Target |
|---|---|
| **Durability** | Never lose a file — the #1 requirement (object stores typically design for ~11 nines) |
| **Consistency** | Metadata strongly consistent per user/namespace; devices converge eventually |
| **Sync latency** | Small changes visible on other devices within seconds |
| **Bandwidth efficiency** | Upload only changed blocks; dedupe identical blocks |
| **Availability** | 99.9%+; clients work offline regardless |
| **Scale** | Hundreds of millions of users, exabytes of data |

---

## Back-of-the-envelope estimation

Assumptions (estimates):

- **500M registered users, 100M daily active**
- Average stored per user **10 GB**
- Each DAU changes **~20 files/day**, average file **500 KB**, average change touches **~1 block**
- Block size **4 MB** (Dropbox has publicly described using 4 MB blocks)
- Dedup + compression saves **~30%** (assumption — real ratios vary by workload)

**Storage**

```
500M × 10 GB                     = 5 EB logical
× 0.7 after dedup/compression    ≈ 3.5 EB physical (before replication/erasure coding)
```

**Write traffic**

```
File changes/day = 100M × 20         = 2B/day
Avg               = 2B / 86,400      ≈ 23k file commits/s
Peak (≈3×)                           ≈ 70k commits/s to the metadata service

Upload bandwidth ≈ 23k/s × 500 KB    ≈ 11.5 GB/s avg ≈ 92 Gbps (~3× at peak)
```

**Read / sync traffic**

```
Each change fans out to ~2–3 other devices of the same user (plus shared-folder members)
→ ~50k–70k "fetch changes" calls/s average, plus block downloads of similar volume
Idle devices hold open long-poll/WebSocket connections:
100M DAU × ~2 devices ≈ 200M concurrent connections at peak — a big connection-tier problem
```

**Metadata size**

```
Assume ~1,000 files per user:
500M × 1,000           = 500B file rows
× ~500 B per row        ≈ 250 TB of file metadata (more with version history) → must be sharded
```

Takeaways: block storage is enormous but simple; **metadata** is the hard, consistency-sensitive part; **notification connections** are a large fan-out tier.

---

## API design

Client ↔ server is split into a **metadata API** and a **block API**.

**1. Commit a file version** (client already chunked and hashed the file)

```http
POST /v1/files/commit
Idempotency-Key: 7c1e...-commit
{
  "namespace_id": "ns_42",
  "path": "/Reports/q3.docx",
  "parent_rev": "rev_17",                     // version this edit was based on
  "size": 9437184,
  "blocks": ["sha256:a1f3...", "sha256:9be0...", "sha256:3c77..."]
}

→ 200 { "status": "NEED_BLOCKS", "missing": ["sha256:9be0..."] }
```

**2. Upload only the missing blocks** (idempotent — the hash *is* the key)

```http
PUT /v1/blocks/sha256:9be0...
<4 MB of bytes>
→ 201 Created        (or 200 if it already existed)
```

**3. Retry the commit**

```http
POST /v1/files/commit   (same body, same Idempotency-Key)
→ 200 { "status": "OK", "rev": "rev_18", "journal_seq": 88412 }

→ 409 { "status": "CONFLICT", "server_rev": "rev_18" }   // someone else committed on top of rev_17
```

**4. Sync: list changes since my cursor**

```http
GET /v1/changes?namespace_id=ns_42&cursor=88400&limit=500
→ 200 { "entries": [
          {"seq": 88401, "op": "upsert", "path": "/Reports/q3.docx", "rev": "rev_18",
           "blocks": ["sha256:a1f3...", "sha256:9be0...", "sha256:3c77..."]},
          {"seq": 88402, "op": "delete", "path": "/old.txt"} ],
        "cursor": 88412, "has_more": false }
```

**5. Wait for changes** (long poll or WebSocket — see [real-time communication](../../../basics/01-networking-fundamentals/05-realtime-communication.md))

```http
GET /v1/changes/wait?namespace_id=ns_42&cursor=88412&timeout=60
→ 200 { "changes": true }        // then call /v1/changes
```

**6. Download blocks**

```http
GET /v1/blocks/sha256:9be0...          (often redirected to a CDN / signed object URL)
```

**7. Share**

```http
POST /v1/shares  { "path": "/Reports", "with": "bob@example.com", "role": "editor" }
```

---

## Data model

| Data | Store | Why |
|---|---|---|
| Blocks (file contents) | **[Object storage](../../../basics/06-building-blocks/06-object-storage.md)**, key = content hash | Immutable, huge, cheap, durable |
| Files, folders, versions, journal | **Sharded SQL** (e.g. MySQL/Postgres) by namespace_id | Needs [ACID transactions](../../../basics/04-databases/03-acid-and-transactions.md) for commits, moves, renames. See [SQL vs NoSQL](../../../basics/04-databases/01-sql-vs-nosql.md) |
| Block index (hash → exists, refcount) | Sharded KV / SQL by hash | Dedup lookups |
| Users, sharing, ACLs | SQL | Relational, permission checks |
| Hot metadata | [Cache](../../../basics/06-building-blocks/03-caching.md) | Folder listings, permission lookups |
| Online devices per namespace | In-memory store of the notification tier | Fan-out of "something changed" |

A **namespace** is a unit of sync — a user's root folder, or a shared folder. Sharing a folder = mounting its namespace into another user's tree.

```sql
files (
  namespace_id   BIGINT,
  file_id        BIGINT,
  path           TEXT,               -- or parent_id + name for cheap folder moves
  latest_rev     BIGINT,
  is_deleted     BOOLEAN,
  PRIMARY KEY (namespace_id, file_id)
)

file_versions (
  namespace_id   BIGINT,
  file_id        BIGINT,
  rev            BIGINT,
  size           BIGINT,
  block_list     TEXT[],             -- ordered content hashes
  device_id      TEXT,
  created_at     TIMESTAMP,
  PRIMARY KEY (namespace_id, file_id, rev)
)

journal (                            -- per-namespace change log
  namespace_id   BIGINT,
  seq            BIGINT,             -- strictly increasing within the namespace
  file_id        BIGINT,
  op             VARCHAR,            -- upsert | delete | move
  rev            BIGINT,
  PRIMARY KEY (namespace_id, seq)
)

blocks (
  hash           CHAR(64) PRIMARY KEY,
  size           INT,
  storage_key    TEXT,
  ref_count      BIGINT
)
```

Sharding by `namespace_id` keeps every commit for a namespace on one shard, so a commit (new version + journal entry + file pointer) is a **single-shard ACID transaction**. See [sharding](../../../basics/04-databases/05-sharding-and-partitioning.md).

---

## High-level architecture

```
  ┌──────────────────────── Desktop / mobile client ────────────────────────┐
  │ File watcher → Chunker + hasher → Local index DB (path → rev, blocks)    │
  │ Sync engine (upload / download / conflict handling) │ Local block cache │
  └───────┬───────────────────────┬────────────────────────────┬────────────┘
          │ metadata (commit,     │ blocks (PUT/GET by hash)   │ long poll /
          │ list changes)         │                            │ WebSocket
          ▼                       ▼                            ▼
   ┌──────────────┐        ┌──────────────┐           ┌──────────────────┐
   │ LB + Metadata│        │ LB + Block   │           │ Notification     │
   │ service      │        │ service      │           │ service          │
   └──┬───────┬───┘        └──────┬───────┘           │ (millions of     │
      │       │                   │                   │  open conns)     │
      │       ▼                   ▼                   └────────▲─────────┘
      │  ┌─────────┐       ┌──────────────┐                    │
      │  │ Cache   │       │ Block index  │                    │ "ns_42 changed"
      │  └─────────┘       │ (hash →      │                    │
      ▼                    │  refcount)   │           ┌────────┴─────────┐
 ┌───────────────────┐     └──────┬───────┘           │ Message queue /  │
 │ Metadata DB       │            │                   │ pub-sub          │
 │ (sharded SQL by   │            ▼                   └────────▲─────────┘
 │  namespace):      │     ┌──────────────┐                    │
 │ files, versions,  │     │ Object store │           ┌────────┴─────────┐
 │ journal, ACLs     │─────┼──────────────┼──────────►│ CDC / outbox     │
 └───────────────────┘     │ (blocks,     │           │ from journal     │
                           │  geo-replic.)│           └──────────────────┘
                           └──────┬───────┘
                                  ▼
                           ┌──────────────┐
                           │ CDN (shared  │
                           │ link downl.) │
                           └──────────────┘
```

### Flow 1 — Upload an edited file

1. File watcher notices `q3.docx` changed. Chunker splits it into blocks and hashes each (SHA-256).
2. Client compares with its local index: only block 2 differs.
3. Client calls `commit` with the full block list and `parent_rev`.
4. Metadata service asks the block index which hashes are missing → returns `NEED_BLOCKS [block2]`.
5. Client `PUT`s block 2 to the block service → object storage; block index records the hash.
6. Client retries `commit`. In **one transaction** on the namespace's shard: check `latest_rev == parent_rev`, insert `file_versions` row, update `files.latest_rev`, append a `journal` row with the next `seq`.
7. The journal append is published (via an outbox table or [change data capture](../../../advanced/02-distributed-transactions/04-change-data-capture.md)) to a [message queue](../../../basics/06-building-blocks/05-message-queues.md).

### Flow 2 — Another device syncs

8. Notification service sees "ns_42 changed" and replies to every device long-polling on ns_42.
9. Each device calls `GET /changes?cursor=<its last seq>` and receives new journal entries in order.
10. For each entry, the device diffs the block list against local blocks and downloads only missing ones.
11. Device reassembles the file into a temp file, atomically renames it into place, updates its local index and cursor.

### Flow 3 — New device / first sync

12. Device starts with `cursor=0` (or a server snapshot + cursor), pages through the listing, downloads blocks lazily or in priority order (recent files first).

---

## Deep dives

### 1. File chunking

*No separate note exists in the repo for this — explained here.*

**Why chunk at all?** Without chunking, changing one byte in a 2 GB video re-uploads 2 GB; a dropped connection restarts the whole upload; two copies of the same file are stored twice.

| Option | How | Pros | Cons |
|---|---|---|---|
| Whole file | Upload the file as one object | Simplest | Huge re-uploads; no partial resume; poor dedup |
| **Fixed-size blocks** ✅ (e.g. 4 MB) | Cut at every 4 MB offset | Simple, fast, easy parallel upload/resume | Inserting 1 byte at the start shifts every boundary → every block "changes" |
| Content-defined chunking (CDC) | Use a rolling hash (e.g. Rabin fingerprint) over a sliding window; cut where `hash % 2^k == 0` | Boundaries move with the content → an insert only changes 1–2 chunks; better dedup | More CPU; variable chunk sizes to manage |

```
Fixed-size, after inserting "X" at the start:
 before: [AAAA][BBBB][CCCC]
 after:  [XAAA][ABBB][BCCC][C]     ← every block changed ❌

Content-defined, boundaries follow content markers (|):
 before: [AAAA|][BBBB|][CCCC|]
 after:  [XAAAA|][BBBB|][CCCC|]    ← only first chunk changed ✅
```

**Recommendation:** fixed-size 4 MB blocks are a solid, simple default (most office/document edits rewrite the file anyway). Mention content-defined chunking as the upgrade for large files with insertions, and **delta sync** (rsync-style diff within a block) as a further optimisation for big files with small edits.

Chunk size trade-off: smaller blocks → better dedup and smaller re-uploads, but more hashes, more metadata rows, more requests. 4 MB is a reasonable middle.

### 2. Content-addressed storage and deduplication

*No separate note exists in the repo for this — explained here.*

**Content addressing** = a block's ID **is** the cryptographic hash of its bytes (`sha256(bytes)`). Consequences:

- **Dedup for free:** same bytes → same hash → same key → stored once.
- **Immutability:** a block never changes; a "changed" block is a new hash. Caches and CDNs can cache forever.
- **Integrity:** the client re-hashes downloaded bytes and compares to the ID — corruption is detectable.
- **Idempotent uploads:** uploading the same block twice is harmless.

```
Alice uploads movie.mp4  → blocks [h1, h2, h3]   → all 3 stored
Bob uploads   movie.mp4  → blocks [h1, h2, h3]   → "already have all" → 0 bytes uploaded
Alice edits a tail frame → blocks [h1, h2, h4]   → only h4 uploaded
```

| Dedup scope | Saves | Risk |
|---|---|---|
| Per file only | Little | None |
| **Per user / per namespace** ✅ (safe default) | Re-uploads, versions, copies | None significant |
| Global (across all users) | Most storage | **Privacy side channel:** if uploads are instant for known files, an attacker can test "does anyone have this exact file?" |

Mitigations for global dedup: still require the client to upload (or prove possession of) the bytes the first time a user references a block; or dedup across users only server-side and invisibly.

**Garbage collection:** a block can be deleted only when no version references it. Keep a **ref count** (or periodic mark-and-sweep over all block lists) and delete only after version history retention expires. Prefer mark-and-sweep with a grace period over trusting ref counts alone — a ref-count bug deletes user data.

### 3. Metadata and the sync protocol

The block store is simple; the **metadata** decides correctness.

| Option for "how do devices learn about changes?" | Pros | Cons |
|---|---|---|
| Clients poll full folder listing | Simple | Wasteful; slow; O(files) per poll ❌ |
| Server pushes full changes over socket | Fast | Lost messages = silent divergence |
| **Per-namespace journal + cursor, with a "something changed" push** ✅ | Ordered, resumable, never misses a change; push is just a hint | Two round trips; journal grows (compact old entries) |

Why this design is robust:
- The **journal** is the source of truth with a strictly increasing `seq` per namespace (generated inside the commit transaction on that shard).
- A device's **cursor** is just "last seq I applied." After being offline for a week, it asks for everything after its cursor.
- The **notification** carries no data — if it's lost or duplicated, nothing breaks; the next long-poll or periodic check catches up.
- This gives each device the same ordered history: per-namespace changes are seen in order, devices converge eventually ([consistency models](../../../basics/05-distributed-systems-theory/02-consistency-models.md)).

**Atomic folder operations:** model folders by `parent_id` + `name` rather than full paths, so a rename/move of a folder with 10,000 files is one row update inside one [transaction](../../../basics/04-databases/03-acid-and-transactions.md), not 10,000.

### 4. Sync conflict resolution

*No separate note exists in the repo for this — explained here.*

A **conflict** happens when two devices edit the same file starting from the same version, and both try to commit.

```
          rev 17 (both laptop and phone have this)
           /                          \
   laptop edits offline          phone edits offline
           |                          |
   commit(parent=17) → rev 18 ✅      |
                                commit(parent=17) → 409 CONFLICT
                                (server latest is 18, not 17)
```

Detection uses **optimistic concurrency**: every commit carries `parent_rev`; the server accepts it only if `parent_rev == latest_rev` (a compare-and-set inside the transaction). This is the same idea as version vectors in [time & clocks](../../../advanced/01-consensus-and-coordination/06-time-and-clocks.md), simplified because the server is the single ordering point per namespace.

| Resolution strategy | How | Pros | Cons |
|---|---|---|---|
| Last-writer-wins | Later commit overwrites | Simple | **Silently loses** someone's edits ❌ |
| Lock files while editing | Pessimistic lock | No conflicts | Breaks offline editing; stale locks |
| **Keep both: "conflicted copy"** ✅ | Loser's version saved as `q3 (Bob's conflicted copy 2026-10-20).docx` | Never loses data; works for any file type | User must merge manually |
| Automatic merge | Three-way merge (text) or operational transform/CRDT (live docs) | Seamless | Only for formats you understand (Google Docs-style editors) |

**Recommendation:** for arbitrary files, **detect with parent_rev, resolve with a conflicted copy** — Dropbox's well-known behaviour. Real-time collaborative editors (Google Docs) are a different system that merges operations live.

Other conflict cases to mention:
- **Edit vs delete:** one device deletes, another edits → keep the edited file (restore it); data wins over deletion.
- **Rename vs edit:** apply both — they touch different fields.
- **Same name created on two devices:** second becomes `name (1).ext`.

### 5. Notification fan-out at scale

Hundreds of millions of idle devices each hold a connection waiting for "your namespace changed."

| Option | Pros | Cons |
|---|---|---|
| Short polling every 30 s | Trivial | Massive wasted QPS, slow sync |
| **Long polling** ✅ | Works through any proxy/firewall; easy to scale statelessly | Reconnect per event/timeout |
| WebSocket | Lowest overhead per event | Sticky stateful connections, harder LB |

Either way: a dedicated, horizontally scaled connection tier keeps an in-memory map `namespace_id → connections`, subscribed to a pub/sub topic per namespace (or per shard). Commits publish to that topic. A shared folder with 10,000 members fans out to 10,000 connections — batch and rate-limit notifications for very large shares.

---

## Scaling, bottlenecks & failures

| What breaks | Handling |
|---|---|
| **Metadata DB write load** | Shard by namespace_id; one commit = one shard; cache folder listings; read replicas for listing/history |
| **Huge shared namespace** (company-wide folder) | It lands on one shard — a hot partition. Split very large namespaces, rate-limit, prioritise. See [sharding](../../../basics/04-databases/05-sharding-and-partitioning.md) |
| **Connection tier** | Hundreds of millions of long-polls: many lightweight servers, async I/O, connection-aware LB |
| **Block upload interrupted** | Blocks are independent and idempotent — just re-send missing ones ([idempotency](../../../basics/05-distributed-systems-theory/04-idempotency-retries-timeouts.md)) |
| **Commit retried after timeout** | `Idempotency-Key` returns the original result instead of creating rev 19 |
| **Notification lost** | Harmless — journal + cursor; clients also poll periodically as a safety net |
| **Popular shared link** | Serve blocks via [CDN](../../../basics/06-building-blocks/04-cdn.md) with signed URLs |
| **Data loss risk** | Object storage replication/erasure coding across zones; [geo-replication](../../../advanced/07-multi-region-and-scale/01-geo-replication.md); metadata backups + point-in-time recovery with near-zero [RPO](../../../advanced/07-multi-region-and-scale/03-disaster-recovery-rpo-rto.md) |
| **Client bug corrupts local files** | Version history and soft deletes let users (and support) restore |
| **Unauthorized access** | Every block/metadata request checks namespace ACLs; signed, short-lived block URLs. See [auth](../../../basics/02-client-server-and-apis/04-authentication-and-authorization.md) |

Ordering matters for durability: **blocks are uploaded and confirmed before the metadata commit**. A crash in between leaves orphan blocks (cleaned up by GC), never a file pointing at missing blocks.

---

## Trade-offs summary

| Decision | Chosen | Gave up |
|---|---|---|
| Storage split | Blocks in object storage, metadata in SQL | One simple store; now two systems must stay in step |
| Chunking | Fixed 4 MB blocks | Best dedup on insert-shifted files (CDC would win) |
| Block identity | Content hash (SHA-256) | Hashing CPU on clients; privacy care for cross-user dedup |
| Dedup scope | Per user/namespace by default | Extra savings of global dedup |
| Metadata consistency | Strong per namespace (single-shard transactions) | Easy cross-namespace atomic ops |
| Sync protocol | Journal + cursor + "changed" hint | Pure push simplicity; an extra round trip |
| Conflicts | Detect via parent_rev, keep conflicted copy | Automatic merging; user does manual merge |
| Notifications | Long polling | Slightly higher overhead than WebSockets |
| Deletion | Soft delete + delayed block GC | Storage cost for retention window |

---

## Interview checklist

- Separate **block storage** (bytes) from **metadata** (files, versions, journal) — say why.
- Do the math: exabytes of blocks, but metadata QPS and **open connections** are the hard scaling parts.
- **Chunk** files (fixed 4 MB; mention content-defined chunking) → resumable, parallel, delta uploads.
- **Content-addressed blocks**: hash = ID → dedup, integrity, immutability, idempotent upload; privacy caveat for global dedup.
- Commit flow: send block list → server returns missing → upload → commit in **one transaction**.
- Sync: per-namespace **journal with seq**, device **cursor**, long-poll "something changed" hint.
- **Conflicts**: optimistic concurrency with `parent_rev`; keep a **conflicted copy**; edit beats delete.
- Shard metadata by **namespace**; handle huge shared folders as hot partitions.
- Durability: blocks before metadata, replication, version history, safe GC with grace period.
