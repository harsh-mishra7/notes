# Monolith vs Microservices

## Brief

**A monolith is one application deployed as a single unit; microservices split that application into many small services that are deployed, scaled, and owned independently and talk over the network.**

Neither is "better." A monolith is simple to build, test, and run, but gets painful when dozens of engineers all change the same codebase and ship it together. Microservices let teams move independently, but you pay for it with network calls, distributed data, and a lot more operational work.

The middle ground most teams should consider first is the **modular monolith**: one deployable, but with strict internal boundaries, so you can split it later if you really need to.

---

## The problem: one codebase, many teams

You start an e-commerce app with 5 engineers. Everything lives in one repo, one process, one database. Life is good.

Three years later you have 150 engineers:

```
                    ┌──────────────────────────────────────┐
  Team Search ────► │                                      │
  Team Cart   ────► │        ONE big application           │ ──► ONE database
  Team Payments ──► │   (build: 40 min, deploy: weekly)    │
  Team Catalog ───► │                                      │
  Team Reviews ───► └──────────────────────────────────────┘
```

Symptoms:

- A bug in the **reviews** code crashes the whole process, so **checkout** goes down too.
- Payments wants to deploy a fix today, but must wait for the weekly release train with everyone else's changes.
- Search needs 20 big machines; the rest of the app needs 3. You can only scale the whole thing together.
- Anyone can query any table, so a "small" schema change breaks code in three other teams.

These are the problems microservices try to solve. Notice they are mostly **people and deployment problems**, not performance problems.

---

## The analogy that makes it click

**A monolith is one big restaurant kitchen. Microservices are a food court.**

- **One kitchen:** every cook shares the same stove, fridge, and head chef. Passing a plate is instant (in-process call). But if the kitchen catches fire, nobody eats. And renovating the grill means closing the whole restaurant.
- **Food court:** each stall (service) has its own staff, its own fridge (database), its own opening hours (deploys). The pizza stall can close for repairs while the sushi stall keeps serving. But now a combo meal means walking between stalls (network calls), stalls can disagree on what's in stock (data consistency), and you need a mall manager, security, and signage (ops, discovery, monitoring).
- **Modular monolith:** one kitchen, but with clearly separated stations and a rule that cooks don't raid each other's fridges. Easy to run, and easy to turn into stalls later.

---

## The vocabulary

| Term | Meaning |
|---|---|
| **Monolith** | One codebase built and deployed as one unit (often one process, one DB). |
| **Modular monolith** | A monolith split into well-defined modules with enforced boundaries. |
| **Microservice** | A small, independently deployable service owning one business capability. |
| **Bounded context** | A part of the business with its own model and language (from Domain-Driven Design). Good service boundary. |
| **Database-per-service** | Each service owns its data; others can't touch its tables directly. |
| **Strangler fig** | Migrating by gradually routing features from the old system to new services. |
| **Distributed monolith** | Services that must be deployed together anyway. All the costs, none of the benefits. |

---

## The three shapes side by side

```
MONOLITH                  MODULAR MONOLITH              MICROSERVICES

┌──────────────┐          ┌──────────────────┐          ┌──────┐  ┌──────┐  ┌──────┐
│ cart  search │          │ ┌─────┐ ┌──────┐ │          │ Cart │  │Search│  │Orders│
│ orders users │          │ │Cart │ │Search│ │          └──┬───┘  └──┬───┘  └──┬───┘
│  (anything   │          │ └──┬──┘ └──┬───┘ │             │ HTTP/gRPC/events │
│  calls       │          │  public APIs only│          ┌──▼───┐  ┌──▼───┐  ┌──▼───┐
│  anything)   │          │ ┌──▼──┐ ┌──▼───┐ │          │ DB 1 │  │ DB 2 │  │ DB 3 │
└──────┬───────┘          │ │Order│ │Users │ │          └──────┘  └──────┘  └──────┘
       │                  │ └─────┘ └──────┘ │
   ┌───▼───┐              └────────┬─────────┘          many deployables,
   │  DB   │                   ┌───▼───┐                many databases
   └───────┘                   │  DB   │ (schema per module)
                               └───────┘
```

| | **Monolith** | **Modular monolith** | **Microservices** |
|---|---|---|---|
| Deployables | 1 | 1 | Many |
| Calls between parts | Function call (ns) | Function call (ns) | Network call (ms) |
| Transactions | Easy, one DB | Easy, one DB | Hard (sagas, outbox) |
| Independent deploys | ❌ | ❌ | ✅ |
| Independent scaling | ❌ | ❌ | ✅ |
| Fault isolation | ❌ | ❌ (same process) | ✅ (if done right) |
| Ops complexity | Low | Low | High |
| Debugging | Stack trace | Stack trace | Distributed tracing |
| Good for | Small teams, new products | Most mid-size teams | Large orgs, many teams |

---

## What microservices actually buy you

| Benefit | What it means |
|---|---|
| **Independent deploys** | Payments ships 10 times a day without waiting on anyone. |
| **Team autonomy** | One team owns one service end to end ("you build it, you run it"). |
| **Independent scaling** | Run 50 search instances and 3 profile instances. |
| **Fault isolation** | Reviews crashing doesn't kill checkout (only if callers handle failure — see [Circuit Breaker & Bulkhead](./03-circuit-breaker-and-bulkhead.md)). |
| **Tech freedom** | The ML team uses Python, the core team uses Go. |
| **Smaller codebases** | New engineers understand one service quickly. |

---

## What they cost you (the part people skip)

### 1. The network is now inside your app

A function call that took nanoseconds now takes milliseconds and **can fail**.

```
Monolith:   getUser(42)  ──►  ~100 ns, never "times out"

Microservices:
  Orders ──HTTP──► Users      ~2–10 ms, can time out, can return 503,
                               can succeed but the response gets lost
```

One page load that fans out to 8 services is only as fast as the slowest one, and only as available as all of them together. Eight services at 99.9% each give roughly 99.2% if all are needed. You now need timeouts, retries, and idempotency everywhere — see [Idempotency, Retries & Timeouts](../../basics/05-distributed-systems-theory/04-idempotency-retries-timeouts.md).

### 2. Data ownership and consistency

With **database-per-service**, no service reads another's tables. That keeps teams decoupled, but:

- **No joins across services.** "Orders with user names" means calling Users or keeping a local copy.
- **No cross-service ACID transactions.** "Reserve stock AND charge card" spans two databases. You need a [Saga](../02-distributed-transactions/02-saga-pattern.md) or [Two-Phase Commit](../02-distributed-transactions/01-two-phase-commit.md) (rarely used here).
- **Publishing events reliably** after a DB write needs the [Transactional Outbox](../02-distributed-transactions/03-transactional-outbox.md).
- Data copies are **eventually consistent**.

```
Shared DB (anti-pattern)              Database-per-service

 Orders ──┐                            Orders ──► orders_db
          ├──► one DB                     │
 Users ───┘   (Orders reads               │ API call or "UserUpdated" event
              users table directly)       ▼
                                       Users ───► users_db
 Users renames a column → Orders breaks   Users can change its schema freely
```

### 3. Operations

Every service needs a CI/CD pipeline, monitoring, alerts, logs, on-call, and security. You also need infrastructure that a monolith never needed:

- [Service Discovery](./02-service-discovery.md) — how does Orders find Users?
- [API Gateway](../../basics/06-building-blocks/02-reverse-proxy-and-api-gateway.md) — one front door for clients
- [Logs, Metrics & Traces](../06-reliability-and-observability/02-logs-metrics-traces.md) — following one request across 10 services
- [API Versioning & Contracts](./05-api-versioning-and-contracts.md) — not breaking callers you don't control
- Often a [Service Mesh](./04-service-mesh.md)

### 4. Testing and debugging

"Works on my machine" now needs 12 services running. End-to-end tests become slow and flaky, so teams lean on contract tests instead.

---

## When to split (and when not to)

**Conway's Law:** systems end up mirroring the communication structure of the organisations that build them. Service boundaries should follow **team** boundaries and **business** boundaries, not technical layers.

| Signal | Lean monolith / modular monolith | Lean microservices |
|---|---|---|
| Team size | One or two teams (< ~20–30 engineers) | Many teams stepping on each other |
| Product maturity | Still finding product-market fit; domain changes weekly | Domain well understood, boundaries stable |
| Deploy pain | Deploys are fine | Release trains, merge conflicts, blocked teams |
| Scaling needs | Uniform | One part needs 10x the resources of others |
| Ops maturity | No CI/CD, no monitoring culture | Solid automation, observability, on-call |

### Splitting by bounded context

Good boundaries come from the business, not from code layers:

```
❌ Split by layer                  ✅ Split by business capability
   ┌──────────────┐                   ┌─────────┐ ┌─────────┐ ┌──────────┐
   │ UI service   │                   │ Catalog │ │ Orders  │ │ Payments │
   ├──────────────┤                   │ (own UI │ │ (own    │ │ (own     │
   │ Logic service│                   │ API, DB)│ │ API, DB)│ │ API, DB) │
   ├──────────────┤                   └─────────┘ └─────────┘ └──────────┘
   │ Data service │                   One feature change touches one service.
   └──────────────┘
   Every feature touches all three.
```

A good test: **can this service be changed and deployed without coordinating with another team?** If most features need changes in 3 services at once, your boundaries are wrong — that's a distributed monolith.

---

## Migrating: the strangler fig pattern

Named after a vine that grows around a tree and slowly replaces it. You never do a "big bang rewrite"; you peel features off one at a time behind a routing layer.

```
Step 1: put a proxy/gateway in front
   Clients ──► [ Gateway ] ──► Monolith (everything)

Step 2: build one new service, route its paths to it
   Clients ──► [ Gateway ] ──┬── /search/*  ──► Search service (new)
                             └── everything else ──► Monolith

Step 3: keep peeling
   Clients ──► [ Gateway ] ──┬── /search/*  ──► Search service
                             ├── /payments/* ──► Payments service
                             └── the rest ──► Monolith (shrinking)

Step 4: monolith is gone (or small enough to leave alone)
```

Tips:

- **Start with an edge capability** that has few dependencies (notifications, search), not the core order flow.
- **Data is the hard part.** Moving code is easy; moving tables is not. A common path: new service reads the monolith DB → then writes its own DB while syncing (e.g. via [Change Data Capture](../02-distributed-transactions/04-change-data-capture.md)) → then owns the data fully.
- Keep the ability to **route back** to the monolith if the new service misbehaves.

---

## Where it's used

| System | Approach |
|---|---|
| **Amazon** | Moved from a large monolith to services in the early 2000s; the "two-pizza team" idea came from this. |
| **Netflix** | Well-known microservices pioneer; built and open-sourced Eureka, Hystrix, Zuul along the way. |
| **Shopify** | Famous for a large **modular monolith** in Ruby on Rails, with tooling to enforce component boundaries. |
| **Uber** | Grew to thousands of microservices, then grouped them into "domains" (DOMA) to tame the complexity. |
| **Stack Overflow** | Long-running example of a largely monolithic app serving huge traffic on few servers. |
| **Amazon Prime Video** (2023 blog post) | Moved one monitoring pipeline from distributed serverless components back into a single process and cut costs sharply. |

---

## Gotchas

- **Microservices don't fix a messy codebase** — they distribute the mess across the network. Fix boundaries first (modular monolith), split second.
- **Shared database = not really microservices.** If two services write the same tables, they are coupled no matter how many repos you have.
- **Chatty services.** If showing one page needs 30 synchronous calls, latency and failure rate explode. Consider async events ([Message Queues](../../basics/06-building-blocks/05-message-queues.md)) or merging services.
- **Too small ("nanoservices").** A service per function means more glue than logic.
- **Shared libraries with business logic** recouple services: upgrading the library forces everyone to redeploy.
- In interviews, **start with a monolith or a few coarse services** and justify each split — it shows judgement.

---

## Trade-offs

| You gain | You pay |
|---|---|
| Independent deploys and team autonomy | Network latency and partial failures |
| Per-service scaling | Distributed data, no cross-service transactions |
| Fault isolation | Ops overhead: pipelines, monitoring, on-call per service |
| Technology choice per service | Harder testing and debugging |
| Smaller, understandable codebases | Versioning and contract management between teams |
