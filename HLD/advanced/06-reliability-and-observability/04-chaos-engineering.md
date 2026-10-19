# Chaos Engineering

## Brief

**Chaos engineering is breaking your own system on purpose, in a controlled way, to find weaknesses before a real outage finds them for you.**

You don't just "pull random plugs". You run an **experiment**: state what "healthy" looks like, predict that the system will stay healthy when a specific failure happens, inject that failure into a small slice of the system, and watch. If the prediction holds, you've gained confidence. If not, you've found a bug — on your schedule, with everyone watching, instead of at 3 AM.

Netflix made the idea famous with **Chaos Monkey**, a tool that randomly kills production servers during business hours.

---

## The problem it solves: redundancy you've never tested is a guess

On paper, your system is resilient:

```
Architecture diagram says:
  ✅ 3 replicas behind a load balancer
  ✅ Database fails over to the replica automatically
  ✅ Circuit breaker + fallback if recommendations are down
  ✅ Multi-AZ deployment
```

What actually happens the first time a database primary dies:

```
02:14  primary DB dies
02:14  failover starts... replica promoted in 25 s ✅
02:14  but app connection pool cached the OLD primary's IP ❌
02:15  all writes fail; retries pile up; thread pools exhausted ❌
02:16  health checks time out → LB marks every app server unhealthy ❌
02:16  full outage. The "automatic" failover worked. Everything around it didn't.
```

Each component worked. The **interactions** between them failed. You can't find these bugs by reading code or with unit tests — only by actually causing the failure in a realistic environment.

---

## The analogy that makes it click

**Fire drills.**

A building can have fire exits, alarms and sprinklers, and still fail in a real fire: the exit door is blocked by boxes, the alarm isn't audible on floor 3, nobody knows where to gather.

A **fire drill** is a controlled fake emergency. You announce it (or not), set off the alarm, and watch what happens. You find the blocked door when nothing is actually burning.

- **Steady state** = "everyone can leave the building in under 4 minutes."
- **Hypothesis** = "even with the main stairwell closed, everyone gets out in under 4 minutes."
- **Blast radius** = do the drill on one floor first, not the whole hospital during surgery.
- **Game day** = the scheduled drill with everyone ready.

---

## The vocabulary

| Term | Meaning |
|---|---|
| **Steady state** | Measurable "normal" behavior, ideally a business metric (orders/min, stream starts/sec, [SLIs](01-sli-slo-error-budgets.md)). |
| **Hypothesis** | Prediction: "steady state will not change when X fails." |
| **Fault injection** | Deliberately causing a failure (kill, delay, error, partition). |
| **Blast radius** | How much of the system / how many users the experiment can affect. |
| **Control vs experiment group** | Untouched traffic vs traffic hit by the fault, to compare. |
| **Abort condition / stop button** | A threshold that automatically halts the experiment and rolls back. |
| **Game day** | A planned session where a team runs failure scenarios together and practices response. |

---

## The principles

From *Principles of Chaos Engineering* (principlesofchaos.org, written by Netflix engineers):

| # | Principle | What it means in practice |
|---|---|---|
| 1 | **Build a hypothesis around steady-state behavior** | Measure outputs users care about (successful checkouts/min), not internals (CPU). |
| 2 | **Vary real-world events** | Inject failures that actually happen: servers dying, latency, bad deploys, full disks, region loss. |
| 3 | **Run experiments in production** | Staging doesn't have real traffic, real data sizes, or real config. Start elsewhere, but production is the goal. |
| 4 | **Automate experiments to run continuously** | Systems change every day; a test passed last quarter proves little today. |
| 5 | **Minimize blast radius** | Start tiny; expand only as confidence grows. |

---

## Anatomy of an experiment (step by step)

```
 1. Define steady state      "checkout success ≥ 99.5%, p99 < 400 ms"
          │
 2. Hypothesis               "If one of 3 payment-service instances dies,
          │                   steady state holds (LB routes around it)."
          ▼
 3. Plan the blast radius    1 instance, 1 region, 1% of traffic, 10 minutes
          │                  abort if success < 99% or p99 > 800 ms
          ▼
 4. Inject the fault         kill the instance
          │
 5. Observe                  compare experiment vs control on dashboards
          │                  (see logs, metrics & traces)
          ▼
 6. Conclude
     ├── ✅ Hypothesis held  → more confidence; widen blast radius next time,
     │                         then automate it
     └── ❌ Hypothesis broke → abort, roll back, file the bug, fix, re-run
```

**Finding a weakness is a success**, not a failure. That's the point.

---

## Types of fault injection

| Category | Fault | What it tests |
|---|---|---|
| **Infrastructure** | Kill a VM / container / pod | Redundancy, auto-restart, LB health checks |
| | Lose an availability zone or a whole region | [Multi-region failover](../07-multi-region-and-scale/02-active-active-vs-active-passive.md), [DR plans](../07-multi-region-and-scale/03-disaster-recovery-rpo-rto.md) |
| **Resource** | CPU hog, memory pressure, fill the disk | Autoscaling, alerting, eviction behavior |
| **Network** | Add latency (e.g. +300 ms), packet loss | Timeouts, [load shedding](03-graceful-degradation-and-load-shedding.md), user-perceived latency |
| | Network partition between services or DB nodes | [Leader election](../01-consensus-and-coordination/01-leader-election.md), split-brain handling, [quorums](../01-consensus-and-coordination/02-quorums.md) |
| | DNS failure | Caching of DNS results, fallbacks |
| **Dependency** | Make a downstream service return errors or hang | [Circuit breakers](../05-microservices-patterns/03-circuit-breaker-and-bulkhead.md), fallbacks, retry budgets |
| **Application** | Inject exceptions at specific code paths | Error handling; Netflix's FIT does this per-request |
| **State / time** | Clock skew, expired certificates | [Clock assumptions](../01-consensus-and-coordination/06-time-and-clocks.md), cert rotation |
| **People / process** | On-call person "unavailable", runbook missing | Escalation paths, documentation |

**Latency is often more revealing than death.** A dead server is quickly detected and removed. A server that answers in 10 s instead of 10 ms ties up threads everywhere and causes cascades.

---

## Netflix and the Simian Army

Netflix moved to AWS around 2010–2011. Cloud instances can disappear at any time, so they decided: if failure is guaranteed, make it **frequent and boring**.

| Tool | What it does |
|---|---|
| **Chaos Monkey** | Randomly terminates production instances during business hours, so every service must survive losing a node. Open-sourced in 2012. |
| **Latency Monkey** | Injects artificial delays into RESTful calls to simulate a degraded dependency. |
| **Chaos Gorilla** | Simulates the loss of an entire AWS availability zone. |
| **Chaos Kong** | Simulates the loss of an entire AWS region; traffic is evacuated to other regions. |
| **Conformity / Janitor / Security / Doctor Monkey** | Housekeeping: find instances not following best practices, clean up unused resources, find security issues, check health. |

Later Netflix moved toward more precise tooling: **FIT** (Failure Injection Testing — inject faults into specific requests via request context) and **ChAP** (Chaos Automation Platform — run experiments on a small slice of traffic with a control group, and stop automatically if metrics diverge).

The cultural effect mattered most: engineers designed every service *assuming* instances would vanish, because they knew they would.

---

## Tools

| Tool | Type | Notes |
|---|---|---|
| **Chaos Monkey** | Open source (Netflix) | Instance termination; current version integrates with Spinnaker. |
| **Gremlin** | Commercial SaaS | "Failure as a service": CPU, memory, disk, network, process, shutdown attacks; scenarios and safety halts. |
| **AWS Fault Injection Service (FIS)** | Managed (AWS) | Experiment templates for EC2, ECS, EKS, RDS, network disruption; stop conditions tied to CloudWatch alarms. |
| **Azure Chaos Studio** | Managed (Azure) | Similar managed fault injection for Azure resources. |
| **Chaos Mesh** | Open source, CNCF | Kubernetes-native: pod kill, network chaos, I/O chaos, time skew, defined as Kubernetes CRDs. |
| **LitmusChaos** | Open source, CNCF | Kubernetes-native; library of ready-made experiments (ChaosHub), workflows. |
| **Toxiproxy** | Open source (Shopify) | TCP proxy that adds latency, drops, timeouts between your app and a dependency; great for tests in CI. |

---

## How to start safely

You don't begin by killing production databases. Build up:

```
 Level 1  Game day in staging            team watches, manual faults
    │
 Level 2  Small production experiments   1 instance, low traffic hours,
    │                                    stop button ready
    ▼
 Level 3  Production, business hours     wider blast radius, people on hand
    │
 Level 4  Automated & continuous         runs in CI/CD or on a schedule,
                                         auto-aborts on SLO breach
```

**Checklist before the first experiment:**

- ✅ **Observability first.** If you can't see steady state on a dashboard, you can't tell whether the experiment hurt anything (see [logs, metrics & traces](02-logs-metrics-traces.md)).
- ✅ **Known failures fixed first.** Don't run chaos to "discover" a bug you already know about.
- ✅ **Clear abort conditions**, automated if possible (e.g. stop if checkout error rate > 1%).
- ✅ **Rollback plan** — how do you undo the fault in seconds?
- ✅ **Tell people.** On-call, support, and dependent teams should know when and what.
- ✅ **Error budget available.** Experiments spend [error budget](01-sli-slo-error-budgets.md); don't run them when it's nearly gone.
- ✅ **Write it up.** Hypothesis, result, follow-up tickets — like a blameless postmortem.

### Running a game day

1. **Pick a scenario** that worries you: "primary DB region goes down", "Kafka broker loses its disk".
2. **Assign roles**: facilitator, person injecting faults, observers, on-call responders.
3. **Predict** what will happen, out loud, before starting.
4. **Inject**, observe, and respond using the real runbooks and alerts.
5. **Debrief**: what surprised us? Which alerts didn't fire? Which runbook was wrong?

Game days test **people and process** as much as software: did the right person get paged, and did they know what to do?

---

## Where it's used

| Organization | How it uses chaos engineering |
|---|---|
| **Netflix** | Chaos Monkey, Chaos Kong region evacuations, ChAP experiments on live traffic. |
| **Amazon / AWS** | GameDay exercises are a long-standing practice; AWS offers FIS as a product for customers. |
| **Google** | DiRT (Disaster Recovery Testing) — large annual exercises simulating disasters, including people being unreachable. |
| **Kubernetes users** | Chaos Mesh / LitmusChaos experiments in CI and staging clusters. |

---

## Gotchas

- **Chaos without observability is just breaking things.** No steady-state metric → no experiment.
- **Blast radius bigger than planned.** A "kill one pod" experiment can trigger a cascade. Always have an automatic stop.
- **Only testing the easy faults.** Killing instances is well understood; slow dependencies, partitions, and clock skew find more bugs.
- **Staging-only chaos** gives false confidence — different traffic, data size, and config.
- **No follow-through.** Finding a weakness and not fixing it is worse than not looking — now it's a known risk.
- **Stateful systems need care.** Partitioning a database cluster can cause data loss if the system isn't built for it. Know the system's guarantees (see [Raft & Paxos](../01-consensus-and-coordination/03-raft-and-paxos.md)) before testing them.

---

## Trade-offs

| ✅ Benefits | ❌ Costs |
|---|---|
| Finds failure-interaction bugs no other test finds | Experiments can cause real user impact (spends error budget) |
| Proves redundancy and failover actually work | Needs mature observability and on-call first |
| Trains on-call responders under calm conditions | Engineering time to design, run, and follow up |
| Builds a culture of designing for failure | Organizational resistance ("you want to break prod?!") |
