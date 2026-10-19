# Backpressure

## Brief

**Backpressure is how a slow consumer signals a fast producer to slow down, so the system doesn't drown in work it can't finish.**

Whenever one component produces data faster than the next can process it, the difference has to go *somewhere*. It piles up in a buffer, gets thrown away, or the producer is made to wait. Backpressure is the deliberate choice of which of these happens — instead of finding out at 3 am when a queue eats all memory and the process crashes.

Every pipeline has a slowest stage. Backpressure is how the rest of the pipeline learns about it.

---

## The problem: producer faster than consumer

An image service accepts uploads at 1,000/s. The thumbnail workers can handle 600/s.

```
Producer: 1,000 msg/s ──► [ buffer ] ──► Consumer: 600 msg/s

backlog grows by 400 msg/s
  after 1 min:   24,000 waiting
  after 1 hour:  1,440,000 waiting   → memory exhausted → crash
                                       (or latency of hours, which is just as bad)
```

Without backpressure:

- **Unbounded in-memory queues** grow until an OutOfMemory crash, losing everything in them.
- **Latency explodes**: a request waits behind a million others; by the time it's processed, the user has given up and retried — adding more load.
- **Failures cascade**: the overloaded service slows down, its callers' threads pile up waiting, and they fall over too.

A message queue ([Message Queues](../../basics/06-building-blocks/05-message-queues.md)) absorbs short spikes. But if the producer is faster **on average**, no buffer is big enough.

---

## The analogy that makes it click

**A kitchen and a waiter during dinner rush.**

The waiter keeps clipping order tickets to the rail. The kitchen can only cook so fast. Options:

- **Buffer:** let tickets pile up on the rail. Fine for a 10-minute rush. Not for all night.
- **Drop:** tell some customers "sorry, kitchen's full" at the door. (Load shedding.)
- **Slow down:** the host stops seating new tables until the kitchen catches up. (Backpressure in its purest form.)
- **Scale out:** call in another cook.

A good restaurant uses all four, and the key insight is the third: **the kitchen controls the pace, not the door.**

---

## The vocabulary

| Term | Meaning |
|---|---|
| **Backpressure** | A signal flowing *upstream* (consumer → producer) that says "slow down". |
| **Bounded queue** | A buffer with a maximum size. When full, something must give. |
| **Push model** | The producer sends data whenever it wants. Consumer must keep up. |
| **Pull model** | The consumer asks for data when it's ready. |
| **Demand / credits** | The number of items a consumer has said it can accept. |
| **Load shedding** | Deliberately rejecting or dropping work to protect the system. |
| **Consumer lag** | How far a consumer is behind the head of a log (e.g. Kafka). |
| **Little's Law** | `items in system = arrival rate × time each spends`. Explains why queues and latency grow together. |

---

## The four options

When work arrives faster than it can be done, you can only:

| Option | How | Good for | Danger |
|---|---|---|---|
| **1. Buffer** | Queue the excess | Short spikes (load leveling) | Unbounded buffer = memory blowup + huge latency |
| **2. Drop / shed** | Reject or discard some work | Metrics, video frames, live telemetry; protecting a server under overload | Data loss; must choose *what* to drop |
| **3. Slow down / block** (true backpressure) | Make the producer wait | Pipelines where every item matters | Pushes the problem upstream; can stall the whole chain |
| **4. Scale out** | Add more consumers | Sustained higher load | Slow to react; limited by partitions, DB, or cost |

```
                          ┌── buffer ────► [▓▓▓▓▓▓░░░░] bounded queue
Producer too fast ────────┼── drop ──────► 429 / 503, sample, keep newest
                          ├── block ─────► producer waits (send() blocks)
                          └── scale ─────► + consumer, + consumer
```

Real systems combine them: **a bounded buffer** for spikes, **blocking** when it fills, **shedding** at the edge if blocking would hurt users, and **autoscaling** on sustained lag.

### Drop strategies

| Strategy | Keeps | Example |
|---|---|---|
| **Drop newest** (reject incoming) | Old work | HTTP 503 / 429 at a busy server |
| **Drop oldest** | Fresh data | Live stock ticker: only the latest price matters |
| **Sample** | A representative fraction | Keep 1% of debug traces under load |
| **Prioritize** | Important work | Shed analytics, keep checkout. See [Graceful Degradation and Load Shedding](../06-reliability-and-observability/03-graceful-degradation-and-load-shedding.md). |

---

## Push vs pull

Who controls the pace decides whether backpressure is natural or bolted on.

```
PUSH                                    PULL
Producer ──send──send──send──► C        Producer ◄──"give me 10"── C
         (consumer must keep up)                 ──10 items──────►
                                                  ◄──"give me 10"──
                                        (consumer never gets more than it asked for)
```

| | **Push** | **Pull** |
|---|---|---|
| Who sets the pace | Producer | Consumer |
| Backpressure | Needs an explicit mechanism (credits, acks, flow-control windows) | **Built in** — you just stop pulling |
| Latency | Lowest (sent immediately) | Slight delay (polling), mitigated with long-polling |
| Examples | Webhooks, RabbitMQ push consumers, WebSockets | Kafka consumers, SQS, Kinesis |

RabbitMQ shows the push-side fix: the **prefetch count** (`basic.qos`) caps how many unacked messages a consumer can hold. Once it hits the limit, the broker stops pushing until acks come back — credit-based backpressure.

---

## TCP flow control: backpressure you already use

TCP solved this decades ago (see [IP, Ports, TCP, UDP](../../basics/01-networking-fundamentals/02-ip-ports-tcp-udp.md)).

```
Sender                                         Receiver
  │ ── data (segments) ──────────────────────►  │  receive buffer: [▓▓▓▓▓░░░]
  │ ◄── ACK, window = 3 KB ("I have 3 KB free") │
  │ ── sends at most 3 KB more ─────────────►   │  app reads slowly...
  │ ◄── ACK, window = 0 ("I'm full, stop") ──── │  [▓▓▓▓▓▓▓▓]
  │   (sender pauses, probes periodically)      │
  │ ◄── window update = 8 KB ──────────────     │  app read data, space freed
  │ ── resumes ────────────────────────────►    │
```

The receiver advertises how much it can take (**receive window**); the sender never exceeds it. A slow application → its socket buffer fills → window shrinks to 0 → sender's writes block → the sender's application slows down. **The pressure travels all the way back.**

HTTP/2 and gRPC add the same idea per stream with their own flow-control windows.

---

## Reactive Streams: backpressure as an API

The **Reactive Streams** spec (adopted in Java 9 as `java.util.concurrent.Flow`; implemented by Project Reactor, RxJava 2+, Akka Streams) bakes demand into the interface:

```
Subscriber                         Publisher
   │ ── subscribe() ─────────────►  │
   │ ◄── onSubscribe(subscription)  │
   │ ── request(5) ──────────────►  │   "I can handle 5"
   │ ◄── onNext × 5 ─────────────── │   publisher MUST NOT send more than requested
   │ ── request(5) ──────────────►  │   (after processing)
   │ ◄── onNext × 5 ─────────────── │
```

It's pull-based demand on top of push-based delivery: the producer pushes, but only up to what was requested. Stream processors use the same idea internally — Flink, for instance, uses **credit-based flow control** between operators, so a slow sink gradually slows every operator upstream all the way back to the source, which then simply reads Kafka more slowly. See [Stream Processing](04-stream-processing.md).

---

## Kafka consumer lag: backpressure via the log

Kafka consumers **pull**, so a slow consumer never gets overwhelmed — it just falls behind. The log itself is the (very large, disk-backed) buffer.

```
Partition 0:  [0 ....................................... 9,800 | 9,801 ... 10,000]
                                                         ▲                    ▲
                                              committed offset          log end offset
                                              (consumer is here)        (newest record)

consumer lag = 10,000 − 9,800 = 200 records
```

| Lag pattern | Meaning | Action |
|---|---|---|
| Small, stable | Healthy | Nothing |
| Spikes then drains | A burst was absorbed | Nothing — buffering working as designed |
| **Growing steadily** | Consumer slower than producer on average | Scale consumers (up to partition count), speed up processing, batch writes |
| Growing toward retention limit | Data will be **deleted before it's read** ❌ | Urgent: scale, or raise retention |

This decouples producer and consumer completely: producers never slow down. That's great for the producer, but it means lag is the **only** signal. **Alert on lag** (in records and in time), e.g. with Kafka's consumer group tools, Burrow, or your metrics stack. See [Kafka Internals](01-kafka-internals.md) and [Logs, Metrics, Traces](../06-reliability-and-observability/02-logs-metrics-traces.md).

Also note: the Kafka **producer** has its own bounded buffer (`buffer.memory`). If the brokers can't keep up, `send()` blocks for up to `max.block.ms`, then throws — backpressure on the producing side.

---

## Bounded queues everywhere

The single most useful rule: **every queue in your system should have a maximum size**, and you should decide what happens when it's full.

```
Unbounded:   [▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓ ...]  → OOM, latency of hours
Bounded:     [▓▓▓▓▓▓▓▓▓▓]  full → block / reject / drop  → visible, controlled failure
```

Little's Law shows why: if 600 items/s are processed and the queue holds 60,000, each new item waits ~100 s. A bound on queue size is really **a bound on latency**. Better to reject fast than to accept work you'll finish after the client has timed out.

Examples:

- Java `ThreadPoolExecutor` with an `ArrayBlockingQueue(1000)` and a rejection policy (`CallerRunsPolicy` makes the submitting thread run the task itself — a neat built-in slowdown).
- Go buffered channels: `make(chan Job, 100)` — sends block when full.
- Server connection limits and request queues that return 503 when full.
- [Rate limiters](../../basics/06-building-blocks/07-rate-limiter.md) at the edge: a fixed cap rather than an adaptive signal, but the same goal.

---

## Where it's used

| System | How it handles backpressure |
|---|---|
| **TCP** | Receive window shrinks to zero; sender pauses |
| **Kafka** | Pull-based consumers + disk log as buffer; lag as the signal; producer `buffer.memory` blocks |
| **RabbitMQ** | Consumer prefetch limits; publisher flow control when broker memory/disk is high |
| **Flink** | Credit-based flow control between tasks, propagating back to sources |
| **Reactive libraries** (Reactor, RxJava, Akka Streams) | `request(n)` demand signaling |
| **gRPC / HTTP/2** | Per-stream flow-control windows |

---

## Gotchas

- **Unbounded queues are a bug waiting to happen.** They hide the problem until they crash.
- **Retries amplify overload.** A struggling service gets *more* traffic from retries. Use backoff, jitter, and [Circuit Breakers](../05-microservices-patterns/03-circuit-breaker-and-bulkhead.md). See [Idempotency, Retries, Timeouts](../../basics/05-distributed-systems-theory/04-idempotency-retries-timeouts.md).
- **Scaling consumers has a ceiling.** In Kafka, consumers beyond the partition count sit idle; the real bottleneck may be the database the consumers write to.
- **Blocking can deadlock** if a stage waits on a stage that waits on it. Keep pipelines acyclic or bound the waits with timeouts.
- **Buffering is for spikes, not for a permanently slow consumer.** If average input > average capacity, only dropping, slowing the producer, or adding capacity helps.
- **Measure queue depth and age, not just throughput.** The oldest item's age tells you the latency your users actually feel.
