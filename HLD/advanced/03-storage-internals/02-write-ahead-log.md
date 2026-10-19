# Write-Ahead Log (WAL)

## Brief

**A write-ahead log is an append-only file where a database records every change *before* applying it to its real data files, so that after a crash it can replay the log and get back to a correct state.**

Databases keep hot data in memory and write it to disk lazily, because writing every change straight to its final spot would be slow. But memory vanishes on a crash. The WAL fixes this: one cheap sequential append makes the change durable, and the expensive work of updating data pages can happen later.

The rule is in the name: **write to the log ahead of the data.** If it's in the log, it's safe. This is how the "D" in [ACID](../../basics/04-databases/03-acid-and-transactions.md) is actually implemented.

---

## The problem: crashes in the middle of a write

You run a transfer: debit Alice ₹500, credit Bob ₹500. These touch two different pages on disk.

```
Without a WAL:

  write Alice's page  ✅
  ── power cut ──  ⚡
  write Bob's page    ❌ never happens

  After restart: ₹500 has vanished. The DB has no idea a transaction was half-done.
```

Even a single page write isn't safe: an 8 KB page may be written as several 4 KB disk sectors, so a crash can leave a **torn page** — half old, half new.

```
With a WAL:

  1. append to log: "txn 42: Alice -500, Bob +500, COMMIT"   ── fsync ──  ✅ durable
  2. tell client "committed"
  3. later, lazily update Alice's and Bob's pages
  ── crash at any point ──
  On restart: read log → txn 42 committed → re-apply it → consistent ✅
```

---

## The analogy that makes it click

**A shop's handwritten ledger.**

A shopkeeper doesn't recount the whole stockroom after every sale. They write one line in the ledger — "sold 2 bags of rice" — and update the shelves when they get a quiet moment. If the shop floods and the shelves are a mess, they open the ledger, start from the last full stock-take, and redo every line after it.

- Ledger = **WAL**
- Shelves = **data files / pages**
- Last full stock-take = **checkpoint**
- Redoing the lines = **crash recovery / replay**

---

## The vocabulary

| Term | Meaning |
|---|---|
| **WAL / redo log / journal** | Append-only file of changes. Different databases use different names. |
| **Log record** | One entry: "in page P, at offset X, change bytes to Y" or "insert row R into table T". |
| **LSN** (Log Sequence Number) | Monotonically increasing position in the log. Every page remembers the LSN of the last change applied to it. |
| **fsync** | OS call that forces buffered data all the way to stable storage. Until it returns, the write may be only in OS memory. |
| **Dirty page** | A page changed in memory but not yet written to its data file. |
| **Checkpoint** | A point where all dirty pages up to some LSN are flushed, so older log can be discarded. |
| **Redo / Undo** | Redo = re-apply committed changes. Undo = roll back uncommitted ones. |
| **Group commit** | Batching many transactions' log records into one fsync. |

---

## The write path, step by step

```
 Client: UPDATE accounts SET bal = bal - 500 WHERE id = 'alice'; COMMIT;
   │
   ▼
 ┌───────────────────────────────────────────────────────────────┐
 │ 1. Change the page in the buffer pool (RAM). Mark it dirty.   │
 │ 2. Append log record to WAL buffer (RAM).                     │
 │ 3. On COMMIT: write WAL buffer to WAL file + fsync.  ◄── the  │
 │                                                    only sync  │
 │ 4. Reply "COMMIT OK" to client.                     disk wait │
 └───────────────────────────────────────────────────────────────┘
   │
   ▼  (seconds or minutes later, in background)
 5. Background writer / checkpointer flushes dirty page to the data file.
```

The key rule: **a dirty page must never reach disk before the log record describing it.** That's what lets recovery always trust the log.

Why this is fast:
- The WAL is **sequential** — always appending at the end.
- Data pages are written **later, in batches**, and a page changed 100 times is written once.

---

## fsync: where durability actually happens

`write()` usually just copies data into the OS page cache. If the machine loses power, that's gone. `fsync()` (or `fdatasync()`, or opening with `O_DSYNC`) forces it to the device.

| Setting | Durable on crash? | Speed |
|---|---|---|
| fsync on every commit | ✅ Yes | Slowest (each commit waits for disk, ~0.1–10 ms) |
| fsync every N ms (async commit) | ❌ May lose last N ms of commits | Much faster |
| Never fsync, rely on OS | ❌ May lose seconds of data | Fastest |

Real knobs:
- **PostgreSQL** `synchronous_commit = off` → commits return before WAL is flushed (risk: lose recent commits, but no corruption).
- **MySQL InnoDB** `innodb_flush_log_at_trx_commit` = 1 (fsync each commit), 2 (write each commit, fsync ~1/s), 0 (both ~1/s).
- **Redis AOF** `appendfsync always | everysec | no` — `everysec` is the common default.

> Gotcha: disks and RAID controllers have their own caches. If they lie about fsync (volatile write cache with no battery), "durable" isn't durable.

---

## Crash recovery (replay)

```
 WAL:  ... ──[LSN 900]──[LSN 950 CHECKPOINT]──[1000]──[1050]──[1100 COMMIT txn 7]──[1150]── ⚡ crash
                              ▲
                    recovery starts here
```

1. **Find the last checkpoint.** Everything before it is already in the data files.
2. **Redo:** read forward from the checkpoint. For each record, if the page's LSN is older than the record's LSN, apply it. (This check makes replay **idempotent** — safe to run twice.)
3. **Undo** (in engines that need it, like InnoDB / ARIES-style): roll back transactions that never logged a COMMIT.
4. Open for traffic.

PostgreSQL avoids a separate undo phase because of MVCC: uncommitted row versions are simply invisible, since their transaction is never marked committed.

**Torn pages:** Postgres writes a **full copy of a page** to the WAL the first time it's modified after a checkpoint (`full_page_writes`), so recovery can restore a clean page. InnoDB uses a **doublewrite buffer** for the same reason.

---

## Checkpoints: keeping the log from growing forever

Without checkpoints the WAL grows forever, and recovery would replay from the beginning of time.

```
 time ──────────────────────────────────────────────────────────►
       [ WAL segments ........................................ ]
              ▲ checkpoint 1         ▲ checkpoint 2
       └── can be deleted/archived ──┘└── needed for recovery ──┘
```

A checkpoint flushes all dirty pages, then records "everything up to LSN X is on disk." Log before X can be recycled.

| Checkpoint often | Checkpoint rarely |
|---|---|
| ✅ Fast recovery (short replay) | ❌ Slow recovery |
| ❌ More I/O (pages written more often, more full-page images) | ✅ Less I/O |

Postgres spreads checkpoint writes over time (`checkpoint_completion_target`) to avoid I/O spikes.

---

## Group commit: making fsync cheap

If every commit needs its own fsync and fsync takes 1 ms, you max out at ~1,000 commits/sec per log. Group commit batches them:

```
 txn A commit ─┐
 txn B commit ─┼──► one WAL write + ONE fsync ──► reply to A, B, C
 txn C commit ─┘
```

While one fsync is in flight, new commits queue up; the next fsync covers all of them. Throughput rises a lot, at the cost of a little extra latency per commit. Postgres (`commit_delay`), MySQL, and LSM engines like RocksDB all do this. Same idea as Kafka batching producer writes.

---

## WAL as a replication stream

The WAL is already an ordered record of every change. So why not ship it to other machines?

```
              WAL records
 Primary ─────────────────────► Replica 1   (replays WAL → identical copy)
    │      (streaming)        └─► Replica 2
    │
    └──► archive (S3) ──► point-in-time recovery: restore backup + replay WAL to 14:32:07
```

| Use | How |
|---|---|
| **Physical replication** | Postgres streaming replication sends WAL bytes; replica replays them. Byte-for-byte copy. See [Replication](../../basics/04-databases/04-replication.md). |
| **Logical replication / CDC** | Decode WAL into row-level events ("row 7 updated: x→y"). Postgres logical decoding, MySQL binlog → Debezium → Kafka. See [Change Data Capture](../02-distributed-transactions/04-change-data-capture.md). |
| **Point-in-time recovery** | Base backup + archived WAL, replay up to any timestamp. |
| **Consensus** | Raft keeps a replicated log; each node applies committed entries to its state machine. See [Raft and Paxos](../01-consensus-and-coordination/03-raft-and-paxos.md). |

This is the deep idea behind "**the log is the database**": tables are just a cached view of the log. Kafka takes it to the extreme — the log *is* the product ([Kafka Internals](../04-event-driven-architecture/01-kafka-internals.md)), and [Event Sourcing](../04-event-driven-architecture/02-event-sourcing.md) applies it at the application level.

Note: MySQL has two logs — the InnoDB **redo log** (crash recovery) and the **binlog** (replication/CDC) — kept consistent via an internal two-phase commit.

---

## Where it's used

| System | How it uses a WAL |
|---|---|
| **PostgreSQL** | WAL in `pg_wal/` (16 MB segments by default); recovery, streaming replication, logical decoding |
| **MySQL InnoDB** | Redo log for recovery; binlog for replication and CDC |
| **SQLite** | Rollback journal by default; optional `WAL` journal mode allows readers during writes |
| **RocksDB / Cassandra** | WAL / commit log protects the memtable until it's flushed to an SSTable ([LSM](01-b-trees-vs-lsm-trees.md)) |
| **etcd, Consul** | Raft log persisted as a WAL before entries are acknowledged |
| **Redis** | AOF (append-only file) — a WAL of commands, replayed on restart |
| **Filesystems** (ext4, XFS, NTFS) | Journaling — same idea for filesystem metadata |
| **Kafka** | The whole storage model is an append-only log |

---

## Gotchas

- **WAL on a slow disk = slow commits.** Every commit waits on WAL fsync. Put the WAL on fast, low-latency storage.
- **Replication slots can fill your disk.** In Postgres, a dead replica or stalled CDC consumer holding a slot prevents WAL cleanup — the primary disk fills up.
- **fsync failures are serious.** In 2018 Postgres developers found that on Linux a failed fsync could silently drop dirty pages and a retry would "succeed." Postgres now treats fsync failure as fatal (PANIC) and recovers from the WAL.
- **Async commit loses data, it doesn't corrupt.** Turning off sync commit is a reasonable trade for some workloads — know exactly how many ms you can lose.
- **Long recovery times.** Infrequent checkpoints + heavy write load = minutes of replay after a crash. That's downtime.
- **"Committed" on primary ≠ on replica.** With async replication a primary crash can lose the tail of the WAL that hadn't shipped yet.

---

## Trade-offs

| Decision | Option A | Option B |
|---|---|---|
| Commit durability | fsync per commit (safe, slower) | Async / batched (fast, small loss window) |
| Checkpoint frequency | Frequent (fast recovery, more I/O) | Rare (slow recovery, less I/O) |
| Replication mode | Synchronous (no loss, higher latency) | Asynchronous (low latency, may lose tail) |
| Log format | Physical (simple, exact, version-bound) | Logical (portable, enables CDC, more work to decode) |

Related: [B-Trees vs LSM Trees](01-b-trees-vs-lsm-trees.md) · [Transactional Outbox](../02-distributed-transactions/03-transactional-outbox.md) · [Disaster Recovery, RPO & RTO](../07-multi-region-and-scale/03-disaster-recovery-rpo-rto.md)
