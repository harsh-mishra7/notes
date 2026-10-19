# B-Trees vs LSM Trees

## Brief

**B-trees and LSM trees are the two main ways a database organizes data on disk: B-trees update sorted pages in place, while LSM trees buffer writes in memory and append them to immutable sorted files that are merged later.**

Every storage engine has to answer one question: *when a write comes in, where on disk does it go?* A B-tree finds the exact page the key belongs to and changes it. An LSM tree never changes old data — it writes new data somewhere fresh and cleans up in the background.

That one choice decides almost everything else: how fast writes are, how fast reads are, how much disk you use, and how much your SSD wears out. The basics note on [Indexing](../../basics/04-databases/02-indexing.md) introduces both; this note goes one level deeper into how they actually work and why you'd pick one.

---

## The problem: disks hate random writes

Say you're storing 1 billion user events and each write touches a random key.

```
B-tree style:  write key 812... → find its page → read 8 KB page → change 100 bytes → write 8 KB page back
               write key 17...  → different page somewhere else on disk → read → change → write
               (each write = random I/O on a different spot)

LSM style:     write key 812... → append to memory buffer
               write key 17...  → append to memory buffer
               ... buffer full → write ONE big sorted file sequentially
```

Sequential writes are much faster than random ones — dramatically so on spinning disks, and still noticeably on SSDs (fewer, larger writes also mean less SSD wear). So for write-heavy workloads (metrics, logs, events, messaging), LSM trees win. For read-heavy workloads where you want one predictable lookup, B-trees win.

---

## The analogy that makes it click

**B-tree = a filing cabinet. LSM tree = an inbox tray plus a weekly filing session.**

- **Filing cabinet (B-tree):** every new document is filed into the correct folder right away. Finding something is fast — open the right drawer, right folder. But filing each document is slow because you walk to the cabinet every time.
- **Inbox tray (LSM):** you drop new documents on a tray (fast!). When the tray is full, you sort it and put it in a box. Every so often you merge boxes together into bigger sorted boxes. Writing is fast, but finding something may mean checking the tray *and* several boxes.

---

## The vocabulary

| Term | Meaning |
|---|---|
| **Page** | Fixed-size block (Postgres 8 KB, InnoDB 16 KB) — the unit a B-tree reads and writes. |
| **B+ tree** | B-tree variant where all values live in leaves and leaves are linked for range scans. |
| **Memtable** | In-memory sorted structure (often a skip list) that holds the newest LSM writes. |
| **SSTable** | Sorted String Table — an immutable, sorted file on disk produced by flushing a memtable. |
| **Compaction** | Background job that merges SSTables, drops overwritten values and deleted keys. |
| **Tombstone** | A marker that says "this key was deleted" (you can't delete in place in an immutable file). |
| **Write amplification** | Bytes written to disk ÷ bytes the app wrote. |
| **Read amplification** | Disk reads needed per logical read. |
| **Space amplification** | Disk space used ÷ size of live data. |

---

## How a B+ tree works

The tree is **wide and shallow**: each internal page holds hundreds of keys, so a billion rows fit in ~3–4 levels.

```
                         ┌──────────────────┐
  root page              │  100  |  500     │
                         └──┬──────┬─────┬──┘
                ┌───────────┘      │     └────────────┐
         ┌──────▼──────┐   ┌───────▼─────┐   ┌────────▼────┐
internal │ 20 | 60     │   │ 200 | 350   │   │ 700 | 900   │
         └─┬───┬───┬───┘   └─────────────┘   └─────────────┘
           ▼   ▼   ▼
leaves  [1..19]→[20..59]→[60..99]→ ...     ← linked list: great for range scans
```

### Read
Start at root, follow the pointer whose range contains your key, reach a leaf. **One page per level** — usually 3–4 page reads, and the top levels are almost always cached in memory.

### Write (in place)
1. Walk down to the right leaf.
2. Modify the page in memory (buffer pool), mark it dirty.
3. Record the change in the [Write-Ahead Log](02-write-ahead-log.md) first, so a crash can't lose it.
4. Flush the dirty page to disk later.

### Page split
If the leaf is full, split it into two half-full pages and push a new separator key up to the parent. Splits can cascade up; if the root splits, the tree grows one level taller.

```
Insert 15 into full leaf [10 11 12 13 14]:

   [10 11 12 13 14 15]  ── too big ──►  [10 11 12]  [13 14 15]
                                             ▲  parent gets separator "13"
```

**Why B-trees are predictable:** every key lives in exactly one place. A read touches one root-to-leaf path. No background merging.

**Their costs:** random writes, rewriting a whole 8–16 KB page to change a few bytes (write amplification), and fragmentation — pages end up partly empty after splits and deletes.

---

## How an LSM tree works

```
                write(k, v)
                     │
         ┌───────────┴────────────┐
         ▼                        ▼
   WAL (append, on disk)    Memtable (sorted, in RAM)
                                  │ full (e.g. 64 MB)
                                  ▼ flush — one sequential write
   Level 0:   [SST] [SST] [SST]          ← may overlap in key range
                  │  compaction
                  ▼
   Level 1:   [a–f] [g–m] [n–s] [t–z]    ← non-overlapping, ~10× bigger
                  │
                  ▼
   Level 2:   [....................]     ← ~10× bigger again
```

### Write path
1. Append to the WAL (for crash safety).
2. Insert into the memtable. **Done — acknowledged.** No disk seek.
3. When the memtable is full, freeze it, start a new one, and flush the frozen one as an SSTable.

### Read path
Check newest to oldest, stop at the first hit:

```
memtable → immutable memtable → L0 SSTables (newest first) → L1 → L2 → ...
```

Without help that's many file reads per lookup. Two tricks make it fast:
- **[Bloom filters](03-bloom-filters.md)** per SSTable answer "definitely not here" so you skip most files.
- **Sparse index + block cache** in each SSTable: jump straight to the right 4–64 KB block.

### Updates and deletes
An update is just a newer version of the key. A delete writes a **tombstone**. Old versions and tombstones are removed only when compaction merges the files they live in.

---

## Compaction strategies

Compaction is where LSM trees pay back the cost of their cheap writes. The strategy you choose trades one amplification for another.

| Strategy | How it works | Write amp | Read amp | Space amp | Used by |
|---|---|---|---|---|---|
| **Size-tiered** | When N SSTables of similar size exist, merge them into one bigger one | ✅ Low | ❌ Higher (many overlapping files) | ❌ High (needs free space to merge, old + new both on disk) | Cassandra default (STCS), ScyllaDB |
| **Leveled** | Each level is ~10× the previous, non-overlapping files; push files down level by level | ❌ Higher (key rewritten once per level) | ✅ Low (≈1 file per level) | ✅ Low (~10% overhead) | RocksDB & LevelDB default, Cassandra LCS |
| **Time-window** | Group SSTables by time bucket; never merge across buckets; drop whole buckets on expiry | ✅ Low | Good for recent-time queries | ✅ Low with TTLs | Cassandra TWCS (time series) |

```
Size-tiered:                      Leveled:
 [s][s][s][s] → [ M ]             L1: [a-f][g-m][n-z]
 [M][M][M][M] → [   L   ]         L2: [a-c][d-f][g-i][j-m][n-q][r-z]
 (few big rewrites)               (each file overlaps few files in next level)
```

Rule of thumb: **write-heavy, rarely-read → size-tiered. Read-heavy or space-sensitive → leveled. Append-only time data with TTL → time-window.**

---

## The three amplifications (the RUM trade-off)

You can't minimize **R**ead, **U**pdate (write), and **M**emory/space overhead all at once. Each engine picks two to be good at.

| | B+ tree | LSM (leveled) | LSM (size-tiered) |
|---|---|---|---|
| Write amplification | Medium–high (whole page per small change) | High-ish (≈ levels × fanout in worst case) | ✅ Low |
| Read amplification | ✅ Low (one path) | Low–medium | ❌ Higher |
| Space amplification | Medium (half-empty pages) | ✅ Low | ❌ High (up to ~2× during merges) |
| Write throughput | Medium | ✅ High | ✅ Very high |
| Point read latency | ✅ Predictable | Good with bloom filters | Variable |
| Range scans | ✅ Excellent (linked leaves) | Good (merge across levels) | OK |
| Latency spikes | Rare | ❌ Compaction can cause stalls | ❌ Compaction can cause stalls |
| Compression | Harder (fixed pages) | ✅ Easy (immutable blocks) | ✅ Easy |

---

## Which databases use which

| Database / engine | Structure |
|---|---|
| **PostgreSQL** | Heap table + B-tree indexes (MVCC writes new row versions; VACUUM cleans up) |
| **MySQL InnoDB** | B+ tree clustered on primary key (rows live in the leaves) |
| **SQLite, SQL Server, Oracle** | B-tree based |
| **MongoDB (WiredTiger)** | B-tree by default |
| **RocksDB, LevelDB** | LSM — embedded libraries others build on |
| **Cassandra, ScyllaDB, HBase** | LSM |
| **CockroachDB** | LSM (Pebble, a RocksDB-inspired Go engine) |
| **TiKV / TiDB, YugabyteDB** | LSM (RocksDB-based) |
| **MyRocks** | MySQL with RocksDB storage engine instead of InnoDB |
| **InfluxDB, many [time-series DBs](06-time-series-databases.md)** | LSM-like / log-structured designs |

---

## Where it's used

| Workload | Better fit | Why |
|---|---|---|
| Banking, orders, user accounts (OLTP) | B-tree | Read-heavy, needs predictable latency and range queries |
| Metrics, logs, IoT events | LSM | Huge write rates, mostly appends |
| Messaging inboxes, activity feeds | LSM | Write-heavy, reads mostly recent data |
| Key-value cache backing store | LSM | Cheap writes, compressible |
| Secondary-index-heavy relational schema | B-tree | Each index is another tree updated in place, reads stay cheap |

---

## Gotchas

- **"LSM = fast, B-tree = slow" is wrong.** LSM writes are cheap *now* but compaction rewrites the data several times later. Total disk I/O can be similar — it's just batched and sequential.
- **Compaction debt.** If writes outpace compaction, L0 files pile up, reads slow down, and engines like RocksDB start **throttling writes** (write stalls). Monitor pending compaction bytes.
- **Tombstone storms.** Deleting lots of keys in Cassandra creates tombstones that reads must skip until compaction removes them — range reads over deleted data can time out.
- **B-tree page splits on random keys.** Random UUID primary keys in InnoDB scatter inserts across pages, causing splits and poor cache use. Time-ordered IDs (UUIDv7, Snowflake IDs) keep inserts at the right edge.
- **Postgres bloat.** MVCC + in-place pages means dead tuples accumulate; autovacuum must keep up.
- **Both need a WAL.** The memtable and the B-tree buffer pool are both in RAM — the [WAL](02-write-ahead-log.md) is what makes either one durable.

---

## Trade-offs

| Choose **B+ tree** when | Choose **LSM tree** when |
|---|---|
| Reads dominate | Writes dominate |
| You need predictable p99 latency | You can tolerate occasional compaction hiccups |
| Lots of range scans and secondary indexes | Mostly point lookups by key or recent-time scans |
| Data is updated in place often | Data is append-mostly, with TTLs |
| Disk space isn't the bottleneck | You want strong compression and low space use (leveled) |

Related: [Bloom Filters](03-bloom-filters.md) · [Write-Ahead Log](02-write-ahead-log.md) · [Row vs Columnar Storage](04-row-vs-columnar-storage.md) · [Hot Keys and Hot Partitions](../07-multi-region-and-scale/04-hot-keys-and-hot-partitions.md)
