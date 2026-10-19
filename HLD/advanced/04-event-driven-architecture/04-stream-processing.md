# Stream Processing

## Brief

**Stream processing means computing results continuously over an endless flow of events, updating answers as each event arrives instead of waiting to process a finished pile of data.**

Batch jobs answer "what happened yesterday?" by running over a complete dataset once a night. Stream processors answer "what is happening right now?" — a fraud score within 100 ms of a card swipe, a live count of riders per city, an alert when error rates spike.

The hard parts are not the arithmetic. They are **time** (events arrive late and out of order), **state** (counting needs memory that must survive crashes), and **windows** (an infinite stream has no "end" to compute a total at).

---

## The problem it solves

A payments company wants to block a card if it's used **more than 5 times in 1 minute**.

```
Batch approach (nightly job):
  02:00  read yesterday's transactions → find suspicious cards → block them
  ❌ the fraudster had ~24 hours to use the card

Stream approach:
  swipe ──► Kafka ──► stream job keeps count per card for the last 1 min
                         │
                         └── count > 5 → emit "BLOCK card 1234"   (within ms)
  ✅ caught on the 6th swipe
```

Same logic, but results arrive while they still matter.

---

## The analogy that makes it click

**Batch is counting votes after polls close. Streaming is a live election ticker.**

The ticker updates as each booth reports. Some booths report late (late data). The ticker shows "results as of 9 pm" even though a few 8:55 pm votes are still in a truck on the way (watermarks). Eventually the ticker declares a count final and stops waiting (allowed lateness). And if the ticker computer crashes, it must restart from a saved tally, not from zero, and must not count any booth twice (checkpoints).

---

## The vocabulary

| Term | Meaning |
|---|---|
| **Stream** | An unbounded, continuously growing sequence of events. |
| **Operator** | One processing step: `map`, `filter`, `join`, `aggregate`. |
| **Stateless operator** | Output depends only on the current event. |
| **Stateful operator** | Output depends on past events too (counts, joins, dedup). Needs stored state. |
| **Window** | A finite slice of the stream to compute over (e.g. "last 1 minute"). |
| **Event time** | When the event actually happened (timestamp set at the source). |
| **Processing time** | When the stream processor sees the event. |
| **Watermark** | The processor's claim: "I believe all events up to time T have arrived." |
| **Late event** | An event whose event time is behind the current watermark. |
| **Checkpoint** | A consistent snapshot of all operator state + input positions, used for recovery. |

---

## Batch vs stream

| | **Batch** | **Stream** |
|---|---|---|
| Input | Bounded (a file, a table, a day's data) | Unbounded (never ends) |
| When it runs | On a schedule | Continuously |
| Latency | Minutes to hours | Milliseconds to seconds |
| Correctness | Easy — all data is present | Harder — data may be late or out of order |
| Failure recovery | Re-run the job | Restore from checkpoint, resume |
| Examples | Daily reports, ML training sets, billing runs | Fraud detection, live dashboards, alerting, real-time recommendations |
| Tools | Spark, Hadoop MapReduce, SQL warehouses | Flink, Kafka Streams, Spark Structured Streaming |

A useful way to see it: **batch is just a stream that happens to end.** Modern engines (Flink especially) treat both with the same API.

---

## Stateless vs stateful operators

```
Stateless — each event handled alone:

  click ──► filter(country == "IN") ──► map(add device_type) ──► out

Stateful — must remember things:

  click ──► keyBy(user_id) ──► count per user ──► out
                                  │
                           state: {u1: 7, u2: 3, u9: 41, ...}
```

| Stateless | Stateful |
|---|---|
| `filter`, `map`, `flatMap`, parse, enrich from static config | count, sum, top-K, dedup, joins between streams, windows, pattern detection |
| Scale freely, restart freely | State must be **partitioned by key**, stored, and checkpointed |

State is partitioned by key: all events for `user_id = u9` go to the same parallel instance, which holds u9's state locally (in memory or an embedded store like **RocksDB**). This is the same idea as partitioning in [Kafka Internals](01-kafka-internals.md) and [Sharding](../../basics/04-databases/05-sharding-and-partitioning.md).

---

## Windows

You can't compute "total sales" over an infinite stream — there's no end. Windows chop the stream into finite chunks.

### Tumbling windows — fixed, non-overlapping

```
size = 1 min
|── 10:00–10:01 ──|── 10:01–10:02 ──|── 10:02–10:03 ──|
   e1 e2 e3          e4                e5 e6
   count = 3         count = 1         count = 2
```

Each event belongs to exactly one window. Use for: "orders per minute", per-hour billing.

### Sliding (hopping) windows — fixed size, overlapping

```
size = 2 min, slide = 1 min
|──── 10:00–10:02 ────|
          |──── 10:01–10:03 ────|
                    |──── 10:02–10:04 ────|
```

An event belongs to several windows. Use for: "moving average over the last 5 minutes, updated every minute". (Kafka Streams calls these **hopping** windows; Flink calls them **sliding**.)

### Session windows — gap-based, variable length

```
gap = 30 min of inactivity

user u1:  x x  x        (40 min quiet)        x x
          └─session 1─┘                       └─session 2─┘
```

A window stays open while events keep coming and closes after a period of silence. Each key gets its own sessions. Use for: user browsing sessions, "how long did this viewer watch".

| Window | Size | Overlap | Typical use |
|---|---|---|---|
| Tumbling | Fixed | ❌ | Per-minute counts, periodic reports |
| Sliding / hopping | Fixed | ✅ | Moving averages, rate over "last N minutes" |
| Session | Varies per key | ❌ (per key) | User activity sessions |

---

## Event time vs processing time

A phone records a tap at **10:00:50**, loses signal in a tunnel, and uploads it at **10:03:10**.

```
event time:       10:00:50   (when it happened)
processing time:  10:03:10   (when we saw it)
```

| | Processing time | Event time |
|---|---|---|
| Window decided by | Wall clock of the processor | Timestamp inside the event |
| Results reproducible on replay? | ❌ No — depends on when you run | ✅ Yes |
| Handles out-of-order data? | ❌ Puts events in the wrong window | ✅ Yes |
| Complexity | Low | Needs watermarks |

For anything that must be correct (billing, analytics, fraud), use **event time**. For more on why clocks are tricky, see [Time and Clocks](../01-consensus-and-coordination/06-time-and-clocks.md).

---

## Watermarks and late data

With event time, when do you **close** the 10:00–10:01 window and emit its result? An event for 10:00:50 might still be in a tunnel.

A **watermark** is a marker flowing through the stream that says: *"no more events with timestamp ≤ T are expected."* When the watermark passes the window end, the window fires.

```
Simple watermark strategy: watermark = max event time seen − 5 s (allowed out-of-orderness)

events arrive:   10:00:58   10:01:02   10:00:59   10:01:07
max seen:        10:00:58   10:01:02   10:01:02   10:01:07
watermark:       10:00:53   10:00:57   10:00:57   10:01:02  ◄ passes 10:01:00
                                                             → fire window [10:00, 10:01)
```

What about an event for 10:00:40 that arrives after that?

| Option | What happens |
|---|---|
| **Drop it** | Default in many setups. Simple, slightly inaccurate. |
| **Allowed lateness** | Keep window state a bit longer; re-emit an **updated** result when late events come (Flink `allowedLateness`, Kafka Streams grace period). |
| **Side output** | Send late events to a separate stream for logging or a batch correction job. |

**The core trade-off:** a later watermark = more complete results but higher latency. An earlier one = fast results that may miss stragglers.

---

## State and checkpoints

A stateful job holding millions of counts crashes. If it restarts from empty state, the counts are wrong. If it restarts from the latest Kafka offset with old state, events are skipped. The fix is to save **state and input positions together**.

```
Flink-style checkpoint (barrier snapshots):

source ──[e][e][BARRIER #42][e][e]──► count op ──[...][BARRIER #42]──► sink

1. Coordinator injects barrier #42 at the sources, noting their Kafka offsets.
2. When an operator sees the barrier, it snapshots its state to durable storage (e.g. S3).
3. When all operators have snapshotted, checkpoint #42 is complete.

On crash: restore every operator's state from #42, rewind sources to #42's offsets, continue.
```

Because state and offsets come from the same consistent cut, every event affects the state **exactly once**, even though some events are re-read after recovery. Getting exactly-once **output** to external systems additionally needs transactional or idempotent sinks — see [Exactly-Once Semantics](../02-distributed-transactions/05-exactly-once-semantics.md).

---

## The main engines

| | **Apache Flink** | **Kafka Streams** | **Spark Structured Streaming** |
|---|---|---|---|
| What it is | Distributed stream processing cluster | A **Java library** inside your app | Streaming API on top of Spark |
| Model | True event-at-a-time | Event-at-a-time | **Micro-batches** by default (small batches every few hundred ms or more) |
| Latency | Very low (ms) | Low (ms) | Higher (sub-second to seconds) |
| Sources | Kafka, Kinesis, files, CDC, many more | **Kafka only** (in and out) | Kafka, files, many more |
| State | RocksDB / heap, checkpointed to S3/HDFS | Local RocksDB, backed up to **compacted Kafka changelog topics** | State store, checkpointed to HDFS/S3 |
| Event time handling | Watermarks, rich windowing | Windows with grace periods | Watermarks (`withWatermark`) |
| Deploy | Run a cluster (or managed service) | Just deploy your app; scale by adding instances | Spark cluster |
| Best for | Complex, low-latency, large-state jobs | Kafka-centric microservices | Teams already on Spark; unified batch + stream |

---

## Where it's used

| System | How it uses stream processing |
|---|---|
| **Fraud detection** | Per-card/per-account windows and patterns, scored in real time |
| **Ride-hailing** | Live supply/demand per area for pricing and matching. See [Ride Matching](../08-case-studies/05-ride-matching.md). |
| **Monitoring and alerting** | Error rates over sliding windows; feeds [Time-Series Databases](../03-storage-internals/06-time-series-databases.md) |
| **CQRS projections** | A projection is a simple stateful stream job. See [CQRS](03-cqrs.md). |
| **ETL / CDC pipelines** | Clean, enrich, and route database changes into warehouses and search. See [Change Data Capture](../02-distributed-transactions/04-change-data-capture.md). |

---

## Gotchas

- **Use event time** for anything that must be correct or replayable.
- **Hot keys** overload one parallel instance. Pre-aggregate or salt the key. See [Hot Keys and Hot Partitions](../07-multi-region-and-scale/04-hot-keys-and-hot-partitions.md).
- **State grows forever** unless you set TTLs or window it. Unbounded `keyBy(user_id)` state on a big site is huge.
- **Changing a job's code can break restoring old state.** Keep operator IDs stable and state schemas compatible.
- **Exactly-once inside the engine is not exactly-once end-to-end.** The sink must cooperate.
- **A slow sink slows the whole pipeline.** See [Backpressure](05-backpressure.md).
