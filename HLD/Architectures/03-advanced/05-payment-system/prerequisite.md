# Payment System — Prerequisites

Study these before attempting the design. **Must know** first, then **Good to know**.

---

## Must know

| Topic | Why you need it here |
|---|---|
| [ACID & transactions](../../../basics/04-databases/03-acid-and-transactions.md) | Money movement must be atomic; touches on double-entry |
| [Idempotency, retries & timeouts](../../../basics/05-distributed-systems-theory/04-idempotency-retries-timeouts.md) | A retried charge must never charge twice |
| [Two-phase commit](../../../advanced/02-distributed-transactions/01-two-phase-commit.md) | Why classic distributed transactions are avoided |
| [Saga pattern](../../../advanced/02-distributed-transactions/02-saga-pattern.md) | Charge → ledger → payout as compensating steps |
| [Transactional outbox](../../../advanced/02-distributed-transactions/03-transactional-outbox.md) | Reliably emitting payment events |
| [Exactly-once semantics](../../../advanced/02-distributed-transactions/05-exactly-once-semantics.md) | Exactly-once effects across services |
| [Consistency models](../../../basics/05-distributed-systems-theory/02-consistency-models.md) | Strong consistency for balances |
| [Circuit breaker & bulkhead](../../../advanced/05-microservices-patterns/03-circuit-breaker-and-bulkhead.md) | Payment provider (Stripe, bank) outages |

## Good to know

| Topic | Why you need it here |
|---|---|
| [Event sourcing](../../../advanced/04-event-driven-architecture/02-event-sourcing.md) | The ledger as an immutable event log |
| [Change data capture](../../../advanced/02-distributed-transactions/04-change-data-capture.md) | Feeding reconciliation and analytics |
| [Distributed locks](../../../advanced/01-consensus-and-coordination/04-distributed-locks.md) | Preventing concurrent processing of one payment |
| [Authentication & authorization](../../../basics/02-client-server-and-apis/04-authentication-and-authorization.md) | Securing payment APIs |
| [SLIs, SLOs & error budgets](../../../advanced/06-reliability-and-observability/01-sli-slo-error-budgets.md) | Payment success-rate targets |
| [Active-active vs active-passive](../../../advanced/07-multi-region-and-scale/02-active-active-vs-active-passive.md) | Multi-region without double-spending |
| [Disaster recovery (RPO / RTO)](../../../advanced/07-multi-region-and-scale/03-disaster-recovery-rpo-rto.md) | RPO of zero for money |

---

**Not in your notes yet:** double-entry ledger design and reconciliation in depth.
