# Active-Active vs Active-Passive

## Brief

**Active-passive means one site serves traffic while a backup waits to take over; active-active means several sites serve traffic at the same time.**

These are the two basic ways to run a system in more than one place (more than one server, AZ, or region). Active-passive is simpler and avoids data conflicts, but the backup sits mostly idle and failover takes time. Active-active uses all capacity and survives failures almost instantly, but every site can change data, so keeping data consistent gets much harder.

Most of this note talks about regions, but the same ideas apply to databases, load balancers, and data centers.

---

## The problem it solves: a site goes down

You run in one region. At 2 a.m. the region has a major outage.

```
No redundancy:       Users ──► Region A ✗        → total outage until A recovers (hours?)

Active-passive:      Users ──► Region A ✗
                           └─► Region B (standby) takes over  → minutes of downtime

Active-active:       Users ──► Region A ✗
                           └─► Region B (already serving) absorbs A's users → seconds
```

The question is how much you are willing to pay — in money and complexity — to shrink that downtime.

---

## The analogy that makes it click

**Active-passive is a pilot and a co-pilot. Active-active is two cashiers at two open counters.**

- **Pilot / co-pilot:** only one person flies the plane. The co-pilot is ready, watching, and takes the controls if the pilot can't. There's never confusion about who's in charge — but there is a hand-over moment.
- **Two open counters:** both cashiers serve customers all the time. If one goes on break, the queue just shifts to the other. No hand-over — but if both counters sell from the same limited stock, they must coordinate so they don't sell the last item twice.

---

## The vocabulary

| Term | Meaning |
|---|---|
| **Primary / active** | The site currently serving traffic (and usually accepting writes). |
| **Standby / passive** | A backup site that is not serving user traffic. |
| **Cold standby** | Backup infrastructure is off or doesn't exist yet; data comes from backups. |
| **Warm standby** | Backup runs at reduced scale with data replicating; needs scale-up to take full load. |
| **Hot standby** | Backup runs at full scale with live data; can take over almost immediately. |
| **Failover** | Moving traffic from the failed site to the backup. |
| **Failback** | Moving traffic back to the original site once it's healthy. |
| **Split brain** | Two sites both believe they are the primary and both accept writes. |
| **Cell** | A self-contained copy of the whole stack serving a subset of users. |

---

## Active-passive

```
                      ┌───────────────────────┐
     Users ──► DNS ──►│  Region A  (ACTIVE)   │
                      │  app + DB leader      │
                      └──────────┬────────────┘
                                 │ async replication
                                 ▼
                      ┌───────────────────────┐
                      │  Region B  (PASSIVE)  │
                      │  app (idle/small)     │  no user traffic
                      │  DB replica           │
                      └───────────────────────┘
```

- ✅ Only one place accepts writes → **no conflicts**.
- ✅ Easy to reason about.
- ❌ Standby capacity is paid for but mostly unused.
- ❌ Failover takes time (detect, promote, reroute) and can lose the last few seconds of async writes.
- ❌ Failover paths are rarely exercised, so they're often broken when you need them.

### Cold vs warm vs hot standby

| | Cold | Warm | Hot |
|---|---|---|---|
| Infra running in backup | ❌ None / minimal | Scaled-down | Full size |
| Data | Restored from backups | Replicating live | Replicating live |
| Takeover time | Hours | Minutes (scale up + promote) | Seconds to a minute |
| Cost | $ | $$ | $$$ |

These map to the DR strategies in [disaster recovery](03-disaster-recovery-rpo-rto.md).

---

## Active-active

```
                         ┌──► Region A (ACTIVE) ◄──┐
     Users ──► GeoDNS /  │    app + DB              │  replication
              anycast ───┤                          │  both ways
                         └──► Region B (ACTIVE) ◄──┘
                              app + DB

     Indian users → A,  US users → B.   A dies → all users → B.
```

- ✅ All capacity is used; nothing idles.
- ✅ Users are served from a nearby region → lower latency.
- ✅ Failover is mostly just "stop sending traffic to the dead region" → seconds.
- ✅ Failover path is exercised every day, because both sites serve live traffic.
- ❌ Data written in both places → conflicts, or you need consensus or careful partitioning (see [geo-replication](01-geo-replication.md)).
- ❌ Each region must have headroom to absorb the other's traffic. Two regions at 70% each can't survive losing one. Keep each at ≤ 50% (or N regions at ≤ (N−1)/N).

---

## Failover, step by step

```
1. DETECT     health checks fail from several vantage points for N seconds
                   (one failed check could be a blip — don't flap)
2. DECIDE     automatic, or a human confirms (many teams keep a human
                   in the loop for region-level failover)
3. FENCE      make sure the old primary cannot accept writes anymore
                   (revoke credentials, cut network, STONITH)
4. PROMOTE    standby DB replica becomes leader
5. REROUTE    DNS / global LB points users to the new site
6. VERIFY     error rates, latency, data sanity
```

Why step 3 matters: if the old primary was only *unreachable*, not dead, and comes back, you now have **split brain** — two leaders accepting writes. [Leader election](../01-consensus-and-coordination/01-leader-election.md) and [distributed locks](../01-consensus-and-coordination/04-distributed-locks.md) cover fencing tokens in detail.

### Failback

Failback is a planned move, not an emergency, and is often riskier than failover because people treat it casually.

1. Rebuild the old site from the *new* primary (its data is stale or divergent).
2. Let it catch up via replication.
3. Do a controlled switchover during low traffic.

Writes made on the old primary that never replicated before the failure must be found and reconciled — or accepted as lost.

---

## Traffic routing between sites

| Method | How it works | Failover speed | Notes |
|---|---|---|---|
| **GeoDNS / latency-based DNS** | DNS answers with the nearest healthy region's IP | Bounded by **TTL** and resolvers that ignore it (seconds to minutes) | Route 53, Cloudflare, NS1. See [DNS](../../basics/01-networking-fundamentals/04-dns.md) |
| **Anycast** | Many sites announce the **same IP** via BGP; internet routing delivers to the nearest one | Fast: withdraw the route and traffic shifts | Cloudflare, Google's global LB front ends, AWS Global Accelerator |
| **Global load balancer** | One global entry point (often anycast) that knows backend health in every region and routes per request | Seconds | Google Cloud global external LB, AWS Global Accelerator, Azure Front Door |
| **Client-side** | App/SDK knows multiple endpoints and retries elsewhere | Fast, but needs smart clients | Mobile apps, internal services |

```
GeoDNS:   user ──► "api.example.com?" ──► DNS ──► 13.x.x.x (Mumbai)
                    cached by resolver for TTL seconds  ← slow to change

Anycast:  user ──► 203.0.113.10 ──► BGP picks nearest PoP ──► healthy region
                    same IP everywhere                       ← fast to change
```

Usually layered: DNS or anycast picks a region, then a regional [load balancer](../../basics/06-building-blocks/01-load-balancer.md) picks a server.

---

## Data consistency challenges in active-active

| Problem | Example | Common fix |
|---|---|---|
| **Write conflicts** | Same profile edited in two regions | Home region per user; LWW for low-value fields; CRDTs |
| **Uniqueness** | Two regions sell the last seat | Single owner region for that inventory, or a consensus-backed store |
| **Read-your-writes** | User saves, next request hits other region, change is missing | Sticky routing to home region |
| **Counters / balances** | Both regions decrement the same balance | Don't make money active-active without strong consistency; or partition ownership |
| **Failover data loss** | Async lag at time of failure | Accept a small RPO, or sync replication for critical data |

A practical pattern: **active-active for stateless serving and reads, single-writer per record for writes.** Every region serves traffic, but each user's writes go to their home region. You get most of the latency and availability benefit without conflicts.

---

## Cost vs complexity

| | Active-passive (cold) | Active-passive (warm) | Active-passive (hot) | Active-active |
|---|---|---|---|---|
| Infra cost | ~1.1x | ~1.3–1.5x | ~2x | ~2x (each site needs headroom) |
| Downtime on site loss | Hours | Minutes | ~1 minute | Seconds |
| Data loss on site loss | Since last backup | Seconds (async lag) | Seconds (async lag) | ~0 to seconds |
| Write conflicts | ✅ None | ✅ None | ✅ None | ❌ Must design for them |
| Latency benefit for far users | ❌ | ❌ | ❌ | ✅ |
| Operational complexity | Low | Medium | Medium | High |
| Failover path tested daily | ❌ | ❌ | ❌ | ✅ |

(Cost multipliers are rough illustrations, not vendor figures.)

---

## Cell-based architecture (briefly)

Instead of one giant deployment per region, split the system into many **cells**: independent, complete copies of the stack, each serving a fixed slice of users.

```
                 ┌────────────── thin routing layer ───────────────┐
                 │   user_id → cell  (lookup table / hash)          │
                 └───┬──────────────┬──────────────┬──────────────┘
                     ▼              ▼              ▼
                 ┌────────┐     ┌────────┐     ┌────────┐
                 │ Cell 1 │     │ Cell 2 │     │ Cell 3 │   each: app + cache + DB
                 │ users  │     │ users  │     │ users  │   no sharing between cells
                 │ 0–1M   │     │ 1M–2M  │     │ 2M–3M  │
                 └────────┘     └────────┘     └────────┘
```

- ✅ **Blast radius**: a bad deploy or poison request takes down one cell (a fraction of users), not everyone.
- ✅ Scale by adding cells; each cell has a known, tested maximum size.
- ✅ Cells can be spread across AZs/regions, and a cell can be evacuated to another.
- ❌ The router becomes critical and must be extremely simple and reliable.
- ❌ Cross-cell features (search across all users, global leaderboards) need separate systems.

AWS uses cell-based designs internally for many services, and Slack has written about moving to a cellular architecture to limit the impact of AZ failures.

---

## Gotchas

- **Untested failover doesn't work.** Run regular game days and [chaos experiments](../06-reliability-and-observability/04-chaos-engineering.md).
- **Capacity trap.** Active-active at 80% per region turns one region failure into a total outage as traffic piles onto the survivor.
- **Shared dependencies.** Two "independent" regions that both depend on one auth service or one config store in region A aren't independent.
- **DNS TTLs lie.** Some clients and resolvers cache far longer than the TTL. Plan for a long tail of traffic to the dead region.
- **Flapping.** Too-sensitive health checks fail over and back repeatedly. Require sustained failure and add hysteresis.
- **Automatic region failover is risky.** A network blip that looks like an outage can trigger a costly, data-losing failover. Many teams automate detection but keep a human approval step for region-level moves.

Related: [geo-replication](01-geo-replication.md), [disaster recovery](03-disaster-recovery-rpo-rto.md), [single point of failure](../../basics/03-core-scalability-concepts/04-single-point-of-failure.md).
