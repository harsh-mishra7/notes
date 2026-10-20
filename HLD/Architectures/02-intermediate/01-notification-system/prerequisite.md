# Notification System — Prerequisites

Study these before attempting the design. **Must know** first, then **Good to know**.

---

## Must know

| Topic | Why you need it here |
|---|---|
| [Message queues](../../../basics/06-building-blocks/05-message-queues.md) | Queue per channel (push, SMS, email) decouples senders from delivery |
| [Idempotency, retries & timeouts](../../../basics/05-distributed-systems-theory/04-idempotency-retries-timeouts.md) | Retries to providers must not send the same notification twice |
| [Rate limiter](../../../basics/06-building-blocks/07-rate-limiter.md) | Respecting provider limits and not spamming users |
| [Caching](../../../basics/06-building-blocks/03-caching.md) | User preferences and device tokens are read on every send |
| [API styles](../../../basics/02-client-server-and-apis/02-api-styles.md) | The internal API other services call to send notifications |
| [Transactional outbox](../../../advanced/02-distributed-transactions/03-transactional-outbox.md) | Not losing a notification when the business DB commits |
| [Circuit breaker & bulkhead](../../../advanced/05-microservices-patterns/03-circuit-breaker-and-bulkhead.md) | Third-party providers (APNs, FCM, Twilio) fail and slow down |

## Good to know

| Topic | Why you need it here |
|---|---|
| [Exactly-once semantics](../../../advanced/02-distributed-transactions/05-exactly-once-semantics.md) | What "exactly once" really means for delivery |
| [Kafka internals](../../../advanced/04-event-driven-architecture/01-kafka-internals.md) | A durable event log feeding the notification workers |
| [Backpressure](../../../advanced/04-event-driven-architecture/05-backpressure.md) | Handling a burst like a marketing blast |
| [Leader election](../../../advanced/01-consensus-and-coordination/01-leader-election.md) | One scheduler for scheduled / delayed notifications |
| [Graceful degradation & load shedding](../../../advanced/06-reliability-and-observability/03-graceful-degradation-and-load-shedding.md) | Dropping low-priority notifications under load |
| [Logs, metrics & traces](../../../advanced/06-reliability-and-observability/02-logs-metrics-traces.md) | Tracking sent / delivered / opened |
| [SLIs, SLOs & error budgets](../../../advanced/06-reliability-and-observability/01-sli-slo-error-budgets.md) | Defining what "delivered on time" means |
