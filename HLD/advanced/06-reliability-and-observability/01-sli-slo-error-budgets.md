# SLIs, SLOs & Error Budgets

## Brief

**An SLO is a reliability target for something users care about, and the error budget is the amount of failure that target still allows you to spend.**

The basics note on [availability vs reliability](../../basics/03-core-scalability-concepts/03-availability-vs-reliability.md#sla-slo-sli) introduced SLI, SLO and SLA in a few lines. This note goes deeper: how to pick a *good* SLI, how to do the error budget math, how to alert on it without paging people for every blip, and what a team actually does when the budget runs out.

The big idea: 100% reliability is the wrong target. Users can't tell 99.99% from 100%, but chasing it would stop you from ever shipping. An SLO turns "how reliable should we be?" into a number that both product and engineering agree on.

---

## The problem it solves: "is the service healthy?" has no answer

Without SLOs, reliability arguments sound like this:

```
Dev team:   "We need to ship the new checkout flow this week."
Ops team:   "No! We had two incidents last month. Freeze everything."
Dev team:   "Two small incidents. Users barely noticed."
Ops team:   "CPU hit 95% on Tuesday!"
Manager:    "...so are we reliable or not?"
```

Nobody can win, because nobody agreed on what "reliable enough" means. CPU at 95% might be fine. Two incidents might be fine. Or not.

With an SLO:

```
SLO:         99.9% of checkout requests succeed, over 30 days
This month:  99.95% so far → 50% of the error budget left
Decision:    Ship it. ✅  (If budget were at 0 → freeze and fix. ❌)
```

The data makes the decision, not whoever argues loudest.

---

## The analogy that makes it click

**An error budget is a monthly allowance of "screw-ups".**

Think of a teenager with a monthly phone data plan of 10 GB.

- **SLI** is the meter: "you've used 6.2 GB."
- **SLO** is the plan: "stay under 10 GB."
- **SLA** is the contract with the phone company: "go over 12 GB and you pay extra."
- **Error budget** is what's left: 3.8 GB. Spend it on whatever you like — videos, games.
- **Burn rate** is how fast you're using it. Used 5 GB in the first 3 days? At that speed you'll run out by day 6. Time to slow down *now*, not on day 29.

You don't try to use zero data — that wastes the plan. You try to use it *wisely*. Same with error budgets: spend them on deploys, experiments and migrations.

---

## The vocabulary

| Term | Meaning |
|---|---|
| **SLI** (Indicator) | A measurement of good behavior, usually a ratio: `good events / valid events`. |
| **SLO** (Objective) | The target for an SLI over a time window: "99.9% over 30 days". |
| **SLA** (Agreement) | A contract with customers, with penalties (refunds, credits). Looser than the SLO. |
| **Error budget** | `1 − SLO`. The fraction of events allowed to be bad in the window. |
| **Compliance window** | The period the SLO is measured over — usually a rolling 28 or 30 days. |
| **Burn rate** | How fast you're spending budget, relative to "exactly use it all by the end of the window". |
| **Error budget policy** | The agreed rules for what happens when budget runs low or out. |

---

## Choosing good SLIs

### Rule 1: measure what users feel

A good SLI answers "**was this user's experience good?**" — not "is this machine busy?"

| ❌ Bad SLI (cause, internal) | ✅ Good SLI (symptom, user-facing) |
|---|---|
| CPU usage < 80% | % of requests that succeed |
| Pod restarts per hour | % of requests faster than 300 ms |
| Database replication lag | % of reads that return data less than 1 min old |
| Queue size | % of jobs finished within 10 minutes |

CPU at 95% with happy users is fine. CPU at 20% with every request failing is an outage. Internal metrics are for *debugging* (see [logs, metrics & traces](02-logs-metrics-traces.md)); SLIs are for *judging*.

### Rule 2: express it as a ratio

```
          good events
SLI  =  ───────────────   × 100%
          valid events
```

"Valid" lets you exclude things that aren't your fault — e.g. `400 Bad Request` from a broken client, or health-check traffic.

### The common SLI types

| Service type | SLI | "Good event" means |
|---|---|---|
| Request/response API | **Availability** | Response is not a 5xx (or a timeout) |
| Request/response API | **Latency** | Response time < threshold (e.g. 300 ms) |
| Data pipeline | **Freshness** | Data processed is newer than X minutes |
| Data pipeline / batch | **Correctness** / **coverage** | Output record is valid / job processed ≥ 99% of input |
| Storage | **Durability** | Object written can be read back later |

### Latency SLIs use percentiles, written as ratios

Averages hide the slow tail (see [why averages lie](../../basics/03-core-scalability-concepts/02-latency-vs-throughput.md#why-averages-lie)). So latency SLOs are written like:

```
"99% of requests complete in under 300 ms"        ← equivalent to p99 < 300 ms
"90% of requests complete in under 100 ms"        ← equivalent to p90 < 100 ms
```

Writing it as "% of requests under X ms" is handy: it turns latency into the same good/valid ratio as availability, so the same error budget math works for both. Many teams set **two** latency thresholds — one for typical (p90) and one for the tail (p99).

### Where to measure

```
User ──► CDN ──► Load balancer ──► API servers ──► DB
  ▲                    ▲                 ▲
  │                    │                 │
 client-side       LB logs          server metrics
 (most accurate,   (good default:   (easy, but misses
  noisiest)         sees all 5xx     requests that never
                    + timeouts)      reached the server)
```

---

## Choosing the SLO target

- **Not 100%.** Every dependency you use (cloud, network, user's phone) is less than 100%. You'd never meet it, and you'd never ship.
- **Look at history.** If you've been at 99.95% for 6 months, 99.9% is realistic. Don't promise 99.99% if you've never hit it.
- **Ask what users notice.** An internal batch report can be 99%. Payments might need 99.95%.
- **Mind your dependencies.** If your service calls three others in series at 99.9% each, you can't promise 99.99% (see [series vs parallel](../../basics/03-core-scalability-concepts/03-availability-vs-reliability.md#availability-math-series-vs-parallel)).
- **Start loose, tighten later.** It's easy to raise an SLO; lowering one feels like failure.

---

## Error budget math (worked)

### Time-based

SLO = **99.9%** over a **30-day** window.

```
Error budget = 1 − 0.999 = 0.001  (0.1%)

30 days = 30 × 24 × 60 = 43,200 minutes
Budget  = 43,200 × 0.001 = 43.2 minutes of "full outage" per 30 days
```

| SLO | Budget (fraction) | Budget per 30 days | Budget per week (approx.) |
|---|---|---|---|
| 99% | 1% | 7.2 hours | 1.7 hours |
| 99.5% | 0.5% | 3.6 hours | 50 minutes |
| 99.9% | 0.1% | 43.2 minutes | 10 minutes |
| 99.95% | 0.05% | 21.6 minutes | 5 minutes |
| 99.99% | 0.01% | 4.3 minutes | 1 minute |

### Request-based (what most teams actually use)

Outages are rarely "everything down". More often, 5% of requests fail for 2 hours. So count **requests**, not minutes.

```
Traffic:    100 million requests per 30 days
SLO:        99.9%
Budget:     100,000,000 × 0.001 = 100,000 failed requests allowed

Incident:   bad deploy, 4% of requests fail for 90 minutes
            traffic during that time ≈ 100M × (90 / 43,200) ≈ 208,000 requests
            failures ≈ 208,000 × 0.04 ≈ 8,300 requests

Budget used: 8,300 / 100,000 ≈ 8.3%   → plenty left ✅
```

A 90-minute partial incident used only 8% of the month's budget. A 45-minute **full** outage would have used ~100%. This is why request-based SLOs are fairer than "minutes of downtime".

---

## Burn rate: how fast you're spending

```
                 actual error rate
Burn rate  =  ────────────────────────
               error rate the SLO allows
```

| Burn rate | Meaning (30-day window) |
|---|---|
| 1 | Exactly on pace — budget hits 0 on day 30 |
| 2 | Budget gone in 15 days |
| 14.4 | Budget gone in ~2 days (30 / 14.4 ≈ 2.1 days) |
| 1000 | Total outage on a 99.9% SLO (100% errors / 0.1% allowed) — budget gone in ~43 min |

Example: SLO 99.9% (allowed error rate 0.1%). Right now 1.44% of requests are failing → burn rate = 1.44 / 0.1 = **14.4**.

---

## Burn-rate alerting

### Why not "alert if error rate > 0.1%"?

```
Option A: alert whenever errors > SLO threshold
  → a 2-minute blip at 0.2% pages someone at 3 AM.         Too noisy ❌
Option B: alert only when the 30-day SLO is already broken
  → you find out after the budget is gone.                  Too late ❌
```

Burn-rate alerts sit in between: **page when you're spending budget fast enough that it matters.**

### Multi-window, multi-burn-rate (Google SRE Workbook recipe)

| Severity | Burn rate | Long window | Short window | Budget spent when it fires |
|---|---|---|---|---|
| 🔴 Page | 14.4 | 1 hour | 5 min | 2% |
| 🔴 Page | 6 | 6 hours | 30 min | 5% |
| 🟡 Ticket | 1 | 3 days | 6 hours | 10% |

How to read the first row: "page if, over the last **1 hour**, we burned at ≥14.4× — **and** we're still burning at ≥14.4× over the last **5 minutes**."

```
Error rate
   │        ┌───────┐
   │        │ fast  │                    ← fast burn: 1h window catches it in minutes → PAGE
   │        │ burn  │
   │ ───────┘       └──────────────────
   │                       ┌───────────────────────────────── slow burn: 3d window → TICKET
   │ ──────────────────────┘
   └──────────────────────────────────────────────────────► time
```

- The **long window** makes sure it's a real problem, not a blip.
- The **short window** makes the alert **stop** quickly once the problem is fixed (otherwise the 1-hour window would keep firing for an hour after recovery).
- **Fast burn → wake a human. Slow burn → file a ticket** for working hours.

Example PromQL shape (99.9% SLO, page row):

```
(
  sum(rate(http_requests_total{code=~"5.."}[1h])) / sum(rate(http_requests_total[1h]))
) > (14.4 * 0.001)
and
(
  sum(rate(http_requests_total{code=~"5.."}[5m])) / sum(rate(http_requests_total[5m]))
) > (14.4 * 0.001)
```

---

## Error budget policy

The budget is only useful if everyone agreed **in advance** what happens when it runs out. A typical written policy:

| Budget left | What the team does |
|---|---|
| > 50% | Ship normally. Run experiments, risky migrations, [chaos tests](04-chaos-engineering.md). |
| 25–50% | Be careful. Extra review for risky changes. |
| < 25% | Slow down. Prioritise reliability bugs in the next sprint. |
| 0% (exhausted) | **Feature freeze** — only reliability fixes and security patches ship until back within SLO. Postmortem required. |

Key points:

- **It's an agreement between product and engineering**, signed off by leadership. Otherwise it gets ignored the first time a big launch is due.
- **It cuts both ways.** Budget left over at month end means you're *too* careful — ship faster, or the SLO could be loosened.
- **Exclusions are written down.** e.g. "an outage caused by our cloud provider still counts" (users don't care whose fault it was), or "planned maintenance with 7 days' notice doesn't count".

---

## Where it's used

| System | How it uses SLOs |
|---|---|
| **Google SRE** | Origin of the error budget model; SRE teams can hand pager duty back to developers if a service keeps blowing its budget. |
| **Cloud providers** (AWS, GCP, Azure) | Publish SLAs per service (e.g. monthly uptime %) with service credits; internal SLOs are stricter. |
| **Prometheus + Sloth / Pyrra** | Open-source tools that generate the recording rules and burn-rate alerts from an SLO definition. |
| **Datadog, Grafana, Google Cloud Monitoring** | Built-in SLO objects with budget dashboards and burn-rate alerts. |

---

## Gotchas

- **Too many SLOs.** 3–5 per service, tied to key user journeys (login, search, checkout). Not one per endpoint.
- **SLO on a metric users don't feel.** "99.9% of pods healthy" can be green while checkout is broken.
- **Low traffic breaks the math.** At 100 requests/hour, one failure is a 1% error rate and fires every alert. Use longer windows, synthetic probes, or combine services.
- **Excluding too much.** If every incident gets excluded as "not our fault", the SLI stops reflecting reality.
- **Aggregating hides big customers.** 99.9% overall can mean one large customer is at 95%. Consider per-tier or per-region SLOs for important segments.

---

## Trade-offs

| Tighter SLO (more nines) | Looser SLO (fewer nines) |
|---|---|
| ✅ Users see fewer failures | ✅ More budget for shipping and experiments |
| ❌ Needs redundancy, multi-region, automation ([active-active](../07-multi-region-and-scale/02-active-active-vs-active-passive.md)) | ✅ Cheaper infrastructure |
| ❌ Slower releases, more process | ❌ Users notice more blips |
| ❌ Each extra nine ≈ 10× cost | ❌ May fall below what customers expect |

Related: [graceful degradation & load shedding](03-graceful-degradation-and-load-shedding.md) (how to stay inside the budget under overload), [disaster recovery, RPO & RTO](../07-multi-region-and-scale/03-disaster-recovery-rpo-rto.md).
