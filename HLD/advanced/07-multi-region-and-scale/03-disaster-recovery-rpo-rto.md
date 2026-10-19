# Disaster Recovery, RPO & RTO

## Brief

**Disaster recovery (DR) is your plan for getting a system and its data back after a major failure, measured by two numbers: how much data you can lose (RPO) and how long you can be down (RTO).**

High availability handles everyday failures — a server dies, a load balancer routes around it. DR handles the big ones: a whole region goes dark, ransomware encrypts your database, an engineer runs `DROP TABLE` on production.

DR is a business decision before it is a technical one. Tighter RPO and RTO cost more money. The job is to pick targets the business actually needs, design to meet them, and **prove** it by testing.

---

## The problem it solves: "we have backups" isn't a plan

A real story: in January 2017, an engineer at GitLab accidentally deleted the data directory on the primary production database while debugging replication. They had five different backup and replication mechanisms. When they went to restore, they discovered most of them weren't working — scheduled backups had been silently failing. They recovered from a staging snapshot taken about six hours earlier, and lost roughly six hours of data. (GitLab published a detailed, very honest post-mortem.)

The lesson: **a backup you haven't restored is not a backup.** DR is about recovery, not about copies.

---

## The analogy that makes it click

**Saving a video game.**

- **RPO** is how often you save. Save every 5 minutes and when you die, you lose at most 5 minutes of progress. Save once a day and you could lose a whole day.
- **RTO** is how long it takes to load the save and get back to playing. A quick-load is seconds; reinstalling the game from disc is an hour.

Saving more often (better RPO) and loading faster (better RTO) are two separate problems with separate costs.

---

## The vocabulary

| Term | Meaning |
|---|---|
| **RPO** (Recovery Point Objective) | Max acceptable data loss, measured in time. "RPO 5 min" = we may lose up to 5 minutes of writes. |
| **RTO** (Recovery Time Objective) | Max acceptable downtime. "RTO 1 h" = service must be back within an hour of the disaster. |
| **Backup** | A point-in-time copy of data stored separately from the live system. |
| **Snapshot** | A fast, often incremental, point-in-time image of a disk or volume. |
| **PITR** | Point-in-time recovery: restore to any moment, not just to a backup's time. |
| **Failover** | Switching to a standby site. |
| **Runbook** | Step-by-step written procedure for a specific incident. |
| **Game day** | A planned exercise where you simulate a disaster and practice recovery. |

---

## RPO vs RTO on a timeline

```
   last good                    DISASTER                                service
   backup/replica               strikes                                 restored
       │                           │                                        │
───────●───────────────────────────●────────────────────────────────────────●──────► time
       │◄──────── RPO ────────────►│◄──────────────── RTO ─────────────────►│
       │   data written here is    │   detect → decide → restore/failover   │
       │   LOST                    │   → verify → reopen traffic            │
```

- **RPO looks backward** from the disaster: how old is the newest copy you can recover to?
- **RTO looks forward**: how long until users are served again?

| | RPO | RTO |
|---|---|---|
| Question | How much data can we lose? | How long can we be down? |
| Driven by | Backup frequency, replication lag | Detection time, automation, standby readiness |
| Improve it with | More frequent backups, continuous replication, sync replication | Hot standby, automated failover, practiced runbooks |
| Zero means | Sync replication to another site | Active-active, traffic just shifts |

Different data deserves different targets. Payments might need RPO ≈ 0; product recommendations can be rebuilt from scratch, so RPO "whatever" is fine.

---

## The four DR strategies

These come from AWS's DR guidance but apply to any cloud or on-prem setup. Ordered from cheapest/slowest to most expensive/fastest.

### 1. Backup & restore

```
Primary region (live)                 Other region
┌──────────────┐   periodic backups   ┌─────────────────┐
│ app + DB     │ ───────────────────► │ backups only    │
└──────────────┘                      │ (object storage)│
                                      └─────────────────┘
Disaster → build infra from code (IaC) → restore data → reroute
```

### 2. Pilot light

The **core data layer** runs in the DR region and replicates continuously; everything else is off, ready to start.

```
Primary                               DR region
┌──────────────┐  continuous repl.    ┌─────────────────┐
│ app servers  │                      │ app: OFF (AMIs, │
│ DB leader    │ ───────────────────► │ IaC ready)      │
└──────────────┘                      │ DB replica: ON  │  ← the "pilot light"
                                      └─────────────────┘
Disaster → start app servers → promote DB → reroute
```

### 3. Warm standby

A **scaled-down but fully working** copy runs in the DR region.

```
Primary (100%)                        DR region (e.g. 10–20%)
┌──────────────┐  continuous repl.    ┌─────────────────┐
│ full stack   │ ───────────────────► │ full stack,     │
└──────────────┘                      │ small scale     │
                                      └─────────────────┘
Disaster → promote DB → scale up → reroute
```

### 4. Multi-site active-active

Both regions serve live traffic at full scale (see [active-active](02-active-active-vs-active-passive.md)).

```
Region A (active) ◄──── replication ────► Region B (active)
Disaster → stop routing to A. Done.
```

### Comparison

| Strategy | Typical RPO | Typical RTO | Cost | What runs in DR region |
|---|---|---|---|---|
| **Backup & restore** | Hours (since last backup) | Hours to a day | $ | Nothing; only backups |
| **Pilot light** | Seconds to minutes | Tens of minutes | $$ | Data layer only |
| **Warm standby** | Seconds to minutes | Minutes | $$$ | Whole stack, scaled down |
| **Multi-site active-active** | ~0 to seconds | ~0 to seconds | $$$$ | Whole stack, full scale |

Pick the cheapest one that meets the business's RPO/RTO. Many companies mix them: active-active for the checkout path, backup & restore for the analytics warehouse.

---

## Backups done right

### The 3-2-1 rule

```
  3  copies of the data        (production + 2 backups)
  2  different storage types   (e.g. database disks + object storage)
  1  copy off-site             (another region / provider / account)
```

A modern extension is **3-2-1-1-0**: plus **1** copy that is offline or **immutable** (can't be deleted or encrypted, even by an admin — e.g. S3 Object Lock), and **0** errors in verified restores. The immutable copy is your defense against ransomware and against attackers who steal admin credentials.

### Replication is not a backup

Replication copies *everything*, including mistakes. `DELETE FROM users` on the leader is faithfully replicated to every replica within milliseconds. You need backups that keep history.

| Threat | Replication saves you? | Backups save you? |
|---|---|---|
| Disk / server dies | ✅ | ✅ (slower) |
| Region outage | ✅ (if cross-region) | ✅ (if off-site) |
| Accidental delete / bad migration | ❌ replicated instantly | ✅ |
| Ransomware / malicious admin | ❌ | ✅ only if immutable/isolated |
| Data corruption from a bug | ❌ | ✅ (if caught within retention) |

### Point-in-time recovery (PITR)

Databases write every change to a log before applying it (see [write-ahead log](../03-storage-internals/02-write-ahead-log.md)). PITR combines a **base backup** with the **archived log**:

```
Sunday 00:00            Wednesday 14:31:59     14:32:00
full backup              last good write        bad migration runs
     │                         │                    │
     ●═══ replay WAL/binlog ═══●                    ✗
     restore here, then replay the log up to 14:31:59 and STOP
```

- RPO becomes "seconds", not "since last nightly backup".
- Postgres does this with base backups + WAL archiving; MySQL with backups + binlogs. Managed services (AWS RDS/Aurora, Cloud SQL) expose it as "restore to time T" within a retention window.
- Restore speed depends on how much log must be replayed — take full backups often enough to bound it.

### Other backup rules

- **Encrypt** backups, and back up the keys separately (a backup you can't decrypt is useless).
- **Separate account / credentials.** If one compromised credential can delete prod *and* backups, you have one copy, not three.
- **Know your retention.** Regulations may require keeping some data for years — and deleting other data (GDPR erasure) even from backups, eventually.
- **Back up config and infra too**: Infrastructure as Code, secrets, DNS records, IAM.

---

## Testing DR

An untested DR plan is a guess. Ways to test, from gentle to brutal:

| Test | What happens | Catches |
|---|---|---|
| **Restore test** | Regularly restore a backup to a scratch environment and verify data | Silent backup failures (the GitLab problem) |
| **Tabletop exercise** | Team walks through the runbook on paper | Missing steps, unclear ownership |
| **Failover drill** | Fail over a non-critical service, or prod during low traffic | Broken automation, stale DNS, missing permissions |
| **Game day** | Simulate a full region loss with the real team on call | Human coordination, real RTO |
| **Chaos experiments** | Inject failures continuously in production | Hidden dependencies — see [chaos engineering](../06-reliability-and-observability/04-chaos-engineering.md) |

Netflix famously runs region evacuation exercises (internally called Chaos Kong) to make sure it can move all traffic out of an AWS region.

Measure the **actual** RPO and RTO during each test and compare them to the targets. If the target is 30 minutes and the drill took 3 hours, the target was fiction.

---

## Runbooks

A runbook is the checklist someone follows at 3 a.m., stressed, possibly not the person who built the system.

```
RUNBOOK: Primary DB region (us-east-1) unavailable

Trigger:      DB health checks failing > 5 min from 3+ monitors
Owner:        On-call DB engineer; incident commander approves failover
Steps:
  1. Confirm outage (cloud status page, cross-region probes)        ~5 min
  2. Freeze writes at the app (feature flag: read_only_mode=on)
  3. Fence old primary (revoke its security group / credentials)
  4. Promote eu-west-1 replica:  <exact command>
  5. Update DB endpoint in config / DNS:  <exact command>
  6. Turn off read_only_mode; watch error rate dashboard <link>
  7. Post status update  <template link>
Verify:       Write a test order; check replication lag of new replicas
Rollback:     <steps>
Last tested:  2026-09-02 (drill took 22 min)
```

Good runbooks have **exact commands**, **links to dashboards**, **who decides**, and a **last tested** date. Automate the steps you can; the runbook then becomes "run this script, check these graphs".

---

## Gotchas

- **Dependencies have their own DR.** Your DB fails over in 2 minutes, but your auth provider, DNS, secrets manager or CI pipeline lives only in the dead region.
- **Restore time is bandwidth-bound.** Restoring 50 TB over a network takes hours or days, not minutes. Compute it before promising an RTO.
- **Caches and queues.** After failover, caches are cold (expect a load spike) and in-flight queue messages in the dead region may be lost or replayed — consumers must be [idempotent](../../basics/05-distributed-systems-theory/04-idempotency-retries-timeouts.md).
- **Detection is part of RTO.** If nobody notices for 40 minutes, a 5-minute failover still means a 45-minute outage.
- **Capacity in the DR region.** In a real regional outage, everyone else is failing over too. Reserved capacity or quotas may matter.
- **Failback is a second migration.** Plan it, don't improvise it.

Related: [availability vs reliability](../../basics/03-core-scalability-concepts/03-availability-vs-reliability.md), [SLOs and error budgets](../06-reliability-and-observability/01-sli-slo-error-budgets.md), [geo-replication](01-geo-replication.md).
