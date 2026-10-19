# Circuit Breaker and Bulkhead

## Brief

**A circuit breaker stops calling a dependency that is failing, and a bulkhead limits how much of your resources any one dependency can use — together they keep one sick service from taking down everything that depends on it.**

In microservices, services call services. When one of them gets slow or starts failing, its callers pile up waiting, run out of threads or connections, and fail too. Then *their* callers fail. This is a **cascading failure**.

The circuit breaker says: "This dependency is broken, stop hammering it and fail fast for a while." The bulkhead says: "Whatever happens to that dependency, it only gets 20 of my threads, not all 200." Add timeouts, careful retries, and fallbacks, and you have the standard resilience toolkit.

---

## The problem: cascading failure

A product page calls Recommendations. Recommendations' database gets slow, and calls that took 50 ms now hang for 30 seconds.

```
Users ──► API (200 worker threads)
              │
              ├──► Product service     ✅ fast
              ├──► Pricing service     ✅ fast
              └──► Recommendations     🐢 hangs 30 s

t = 0s     a few threads stuck waiting on Recommendations
t = 5s     100 threads stuck
t = 10s    all 200 threads stuck waiting  ──► API can't serve ANYTHING ❌
           even pages that don't need recommendations fail
t = 15s    API's callers (gateway, mobile BFF) also run out of threads ❌
```

A **non-critical** feature (recommendations) took down the **whole site**. The real killer was not the failure — it was the **slowness** plus **shared resources**. A fast failure is cheap; a hang ties up a thread for its whole duration.

Retries make it worse: if every caller retries 3 times, the struggling service now gets 3–4x the load exactly when it's weakest (a **retry storm**).

---

## The analogy that makes it click

**Circuit breaker = the breaker in your home's electrical panel.** When a faulty appliance draws too much current, the breaker trips and cuts power to that circuit, so the wiring doesn't catch fire. Later you flip it back on to see if the problem is fixed.

**Bulkhead = the watertight compartments in a ship's hull.** If one compartment floods, the walls (bulkheads) stop the water from spreading, and the ship stays afloat. Without them, one hole sinks the whole ship.

---

## The vocabulary

| Term | Meaning |
|---|---|
| **Cascading failure** | A failure in one service spreading to its callers, then theirs. |
| **Circuit breaker** | A wrapper around calls that tracks failures and "trips" to block calls when failures are too high. |
| **Closed / Open / Half-open** | Breaker states: normal / blocking all calls / letting a few test calls through. |
| **Failure-rate threshold** | E.g. "trip if ≥ 50% of the last 100 calls failed." |
| **Bulkhead** | A separate, limited pool of threads/connections per dependency. |
| **Fallback** | What you return when the real call fails or is blocked. |
| **Fail fast** | Return an error immediately instead of waiting. |

---

## Circuit breaker states

```
                 failure rate ≥ threshold
                 (e.g. 50% of last 100 calls)
      ┌────────────┐ ─────────────────────────────► ┌────────────┐
      │   CLOSED   │                                 │    OPEN    │
      │ calls flow │                                 │ calls fail │
      │ normally,  │                                 │ fast, no   │
      │ failures   │                                 │ network    │
      │ counted    │                                 │ call made  │
      └────────────┘ ◄──────┐                        └─────┬──────┘
             ▲              │                              │
             │              │ test calls fail              │ wait duration
  test calls │              │ → back to OPEN               │ expires (e.g. 30 s)
  succeed    │        ┌─────┴──────┐                       │
             └─────── │ HALF-OPEN  │ ◄─────────────────────┘
                      │ allow a few│
                      │ trial calls│
                      └────────────┘
```

Step by step:

1. **Closed (normal).** Every call goes through. The breaker records successes and failures (and slow calls) over a sliding window — last N calls or last N seconds.
2. **Trip to Open.** Once the window has enough calls (a minimum, so 1 failure out of 2 doesn't trip it) and the failure rate crosses the threshold, the breaker opens.
3. **Open.** Calls fail **immediately** with a "circuit open" error — no thread waits, no load hits the sick service. This gives it room to recover.
4. **Half-open.** After the wait duration, the breaker lets a small number of trial calls through.
5. **Back to Closed** if the trials succeed, or **back to Open** (restart the timer) if they fail.

What counts as a failure matters: timeouts, connection errors, and 5xx usually count. A 404 or 400 usually should **not** — that's the caller's fault, not the dependency being unhealthy.

---

## Bulkheads: isolate the blast radius

The breaker needs time to notice failures. Meanwhile, threads still pile up. Bulkheads cap the damage.

```
WITHOUT bulkheads                          WITH bulkheads
one shared pool of 200 threads             a pool per dependency

┌───────────────────────────────┐          ┌──────────────┐ ┌──────────────┐
│ ██████████████████████████████│          │ Product: 80  │ │ Pricing: 60  │
│ all 200 stuck on Recs  ❌     │          │ ✅ healthy   │ │ ✅ healthy   │
└───────────────────────────────┘          └──────────────┘ └──────────────┘
                                           ┌──────────────┐
Everything is down.                        │ Recs: 20     │  full → extra calls
                                           │ ████████ ❌  │  rejected instantly
                                           └──────────────┘
                                           Only recommendations are degraded.
```

Common kinds of bulkhead:

| Type | How it isolates | Notes |
|---|---|---|
| **Thread-pool bulkhead** | Each dependency gets its own thread pool and queue. | Strong isolation; costs extra threads and context switching. Hystrix's default. |
| **Semaphore bulkhead** | A counter limits concurrent calls (e.g. max 20) on the caller's own thread. | Cheap; good for async/non-blocking code. Can't interrupt a hung call — pair with a timeout. |
| **Connection-pool limits** | Separate HTTP/DB connection pools per dependency, with max sizes. | Envoy enforces `max_connections`, `max_pending_requests`, `max_requests` per upstream cluster. |
| **Infrastructure bulkheads** | Separate instances/clusters for different customers or traffic types. | E.g. keep batch jobs off the cluster serving live users; cell-based architecture. |

---

## Fallbacks: what to return instead

When the breaker is open or the bulkhead is full, the caller needs an answer.

| Fallback | Example |
|---|---|
| **Cached / stale value** | Show yesterday's recommendations from cache. |
| **Default value** | Show "Popular items" instead of personalised ones. |
| **Degraded feature** | Hide the recommendations widget entirely. |
| **Queue for later** | Accept the review, store it, process when the service recovers. |
| **Fail fast with clear error** | For critical paths (payments), a fast honest error beats a fake success. |

Never fall back to something that does the same expensive work, and never fake success for operations that must really happen (charging a card). See [Graceful Degradation & Load Shedding](../06-reliability-and-observability/03-graceful-degradation-and-load-shedding.md).

---

## Putting it together with timeouts and retries

Each tool covers a different gap. The basics are in [Idempotency, Retries & Timeouts](../../basics/05-distributed-systems-theory/04-idempotency-retries-timeouts.md).

| Tool | Protects against | Without it |
|---|---|---|
| **Timeout** | A single slow call | Threads hang forever |
| **Retry** (with backoff + jitter) | Brief, random blips | Users see transient errors |
| **Circuit breaker** | A dependency that is *persistently* failing | Retries pile load onto a dying service |
| **Bulkhead** | One dependency eating all resources | Unrelated features fail too |
| **Fallback** | Having nothing to show | Error page |

A typical order of wrapping (outermost first):

```
request ──► [ Fallback ]
              └► [ Retry (max 2, backoff + jitter) ]
                   └► [ Circuit breaker ]
                        └► [ Bulkhead (max 20 concurrent) ]
                             └► [ Timeout (300 ms) ]
                                  └► network call ──► Recommendations
```

- The **timeout** is innermost so every attempt is bounded.
- The **breaker** sits inside the retry, so each attempt is counted, and once it opens, retries fail instantly instead of hitting the network.
- Libraries differ in default ordering, so check yours (Resilience4j documents its own decorator order).

Rules of thumb:

- Only retry **idempotent** operations, and use a **retry budget** (e.g. retries ≤ 10% of requests) so retries can't multiply load.
- Set timeouts from real latency data (e.g. a bit above p99), and make sure the **caller's** timeout is longer than the sum of what it waits on downstream.
- Retry at **one layer** only. Retries at 3 layers × 3 attempts each = 27 calls per user request.

---

## Tools and libraries

| Tool | What it provides |
|---|---|
| **Netflix Hystrix** (Java) | Popularised circuit breakers + thread-pool bulkheads + fallbacks. **In maintenance mode since 2018**; Netflix recommends Resilience4j or adaptive approaches instead. |
| **Resilience4j** (Java) | Lightweight, functional library: CircuitBreaker, Bulkhead (semaphore and thread-pool), Retry, RateLimiter, TimeLimiter. The common Spring Boot choice today. |
| **Polly** (.NET) | Retry, circuit breaker, timeout, bulkhead, fallback policies. |
| **Envoy proxy** | Circuit breaking as **connection/request limits** per upstream (closer to a bulkhead) + **outlier detection**: ejects individual hosts after e.g. N consecutive 5xx, for a growing ejection time, then lets them back. |
| **Istio / Linkerd** | Configure the above in the mesh, so apps get it without code changes. See [Service Mesh](./04-service-mesh.md). |

Note the difference: a library circuit breaker usually trips for a **whole dependency**; Envoy's outlier detection ejects **individual bad instances** while keeping healthy ones in rotation. Both are useful.

---

## Where it's used

| System | How it uses these patterns |
|---|---|
| **Netflix** | Built Hystrix to keep one failing backend from breaking the whole streaming UI; fallbacks like generic rows instead of personalised ones. |
| **Spring Cloud apps** | Spring Cloud Circuit Breaker with Resilience4j as the usual implementation. |
| **Envoy-based meshes (Istio)** | `DestinationRule` with `connectionPool` limits (bulkhead) and `outlierDetection` (per-host ejection). |
| **AWS** | Cell-based architectures and shuffle sharding — bulkheads at the infrastructure level, so one bad customer or deploy affects only a slice. |

---

## Gotchas

- **Thresholds need tuning.** Too sensitive → breaker flaps on normal noise. Too loose → it trips after the damage is done.
- **Minimum call volume.** Without it, 1 failure out of 1 call = 100% failure rate and the breaker trips at 3 a.m. on low traffic.
- **One breaker per instance of the caller.** With 50 caller instances, each has its own view; they trip at slightly different times. That's usually fine.
- **Half-open thundering herd.** If every caller instance probes at the same moment, a recovering service gets hit hard. Keep trial calls few.
- **Monitor breaker state.** An open breaker is an alert-worthy event, and a fallback that silently runs for weeks hides a real outage.
- **A breaker doesn't fix the root cause** — it buys time and limits damage.
