# Payment System — Architecture

## Brief

**A payment system moves money from a buyer to a seller correctly — exactly once, never lost, and always explainable to the cent.**

Our system (think the payments backend of an e-commerce marketplace) accepts a checkout, charges the buyer's card through an external **Payment Service Provider (PSP)** such as Stripe, Adyen or a bank gateway, records every money movement in a **double-entry ledger**, pays sellers out later, and **reconciles** its records against the PSP and bank every day. Throughput is modest; correctness is everything.

---

## The analogy that makes it click

**It's a bank branch with a very strict accountant.**

- The **teller** (payment service) takes your request and gives you a numbered receipt (idempotency key) — show the same receipt twice and you're not charged twice.
- The teller doesn't hold the money — they phone the **card network's clearing house** (the PSP) to actually move it.
- The **accountant** (ledger) writes every movement in a book where each entry has two sides: money leaves one account and enters another. The columns must always add up to zero. Nothing is ever erased — mistakes are fixed with a new correcting entry.
- At the end of each day, the accountant compares the book line by line against the **bank statement** (reconciliation). Any mismatch goes to a human.

---

## Requirements

### Functional

| Requirement | Notes |
|---|---|
| Pay-in | Charge a buyer (card, wallet) for an order via a PSP |
| Pay-out | Transfer seller earnings (minus fees) to their bank account on a schedule |
| Refunds | Full or partial |
| Payment status | Query status; notify the order service and the buyer |
| Ledger | Record every money movement; balances per account |
| Reconciliation | Daily match against PSP and bank settlement reports |

### Non-functional

| Requirement | Target |
|---|---|
| **Correctness** | No double charges, no lost payments, ledger always balances |
| **Exactly-once effect** | Retries everywhere, yet each payment's effect happens once |
| **Durability** | RPO = 0 for money data (synchronous replication) |
| **Consistency** | Strong for ledger and payment state ([consistency models](../../../basics/05-distributed-systems-theory/02-consistency-models.md)) |
| **Availability** | High (e.g. 99.95%+), but **correctness beats availability** — fail rather than guess |
| **Latency** | Checkout response in ~1–3 s (dominated by the PSP / card network) |
| **Security & compliance** | Never store raw card numbers (PCI DSS scope reduction); audit trail |
| **Auditability** | Every state change and ledger entry is immutable and traceable |

---

## Back-of-the-envelope estimation

Assumptions (estimates):

- **10M payments/day**, peak **10×** average (sales events)
- Each payment produces **~4 ledger entries** (charge, fee, seller credit, later payout)
- Payment record ~**1 KB**, ledger entry ~**200 B**, event/audit rows ~**1 KB** per payment

**Throughput**

```
Average  = 10M / 86,400 s        ≈ 115 payments/s
Peak     = 115 × 10              ≈ 1,150 payments/s
Ledger writes at peak ≈ 1,150 × 4 ≈ 4,600 entries/s
```

That's well within a single well-tuned relational primary (with headroom you might shard later). **Volume isn't the hard part — correctness is.**

**Storage**

```
Payments: 10M × 1 KB         = 10 GB/day
Ledger:   10M × 4 × 200 B    = 8 GB/day
Events/audit: ~10 GB/day
Total ≈ 28 GB/day ≈ ~10 TB/year — kept for 7+ years for audit/regulation (≈ 70 TB)
```

**PSP calls**

```
~1,150/s at peak, each taking ~300 ms–2 s
→ ~1,150 × 2 s ≈ 2,300 in-flight PSP calls at peak → size connection pools / workers accordingly
```

---

## API design

**1. Create a payment** (called by the checkout/order service)

```http
POST /v1/payments
Idempotency-Key: order_98123-attempt-1
{
  "order_id": "order_98123",
  "buyer_id": "u_42",
  "amount": 249900,                  // integer minor units (paise/cents) — never floats
  "currency": "INR",
  "payment_method_token": "pm_tok_7Hq...",   // token from PSP's hosted fields, not a card number
  "splits": [ { "seller_id": "s_77", "amount": 249900 } ]
}

→ 201 { "payment_id": "pay_5k2", "status": "PROCESSING" }
→ 200 { "payment_id": "pay_5k2", "status": "SUCCEEDED" }   // same key replayed → same result
→ 200 { "payment_id": "pay_5k2", "status": "REQUIRES_ACTION",
        "next_action": { "redirect_url": "https://psp.example/3ds/..." } }  // 3-D Secure / OTP
```

**2. Get status**

```http
GET /v1/payments/pay_5k2
→ { "payment_id": "pay_5k2", "status": "SUCCEEDED", "amount": 249900, "currency": "INR",
    "psp_reference": "ch_3Nf...", "updated_at": "2026-10-20T10:12:03Z" }
```

**3. Refund**

```http
POST /v1/payments/pay_5k2/refunds
Idempotency-Key: refund-ticket-5531
{ "amount": 50000, "reason": "item_damaged" }
→ 201 { "refund_id": "re_88", "status": "PROCESSING" }
```

**4. PSP webhook** (PSP → us; signature verified, processed idempotently by PSP event ID)

```http
POST /v1/webhooks/psp
X-PSP-Signature: t=1792..., v1=5f2a...
{ "id": "evt_1a2b", "type": "charge.succeeded",
  "data": { "psp_reference": "ch_3Nf...", "metadata": { "payment_id": "pay_5k2" } } }
→ 200
```

Rules: amounts are **integers in minor units**, every mutating call requires an **Idempotency-Key** ([idempotency](../../../basics/05-distributed-systems-theory/04-idempotency-retries-timeouts.md)), APIs are authenticated service-to-service (mTLS / signed tokens — see [auth](../../../basics/02-client-server-and-apis/04-authentication-and-authorization.md)).

---

## Data model

Everything money-related lives in a **relational database with ACID transactions** (e.g. PostgreSQL / MySQL with synchronous replicas, or a distributed SQL database). See [ACID & transactions](../../../basics/04-databases/03-acid-and-transactions.md).

```sql
payments (
  payment_id       VARCHAR PRIMARY KEY,
  order_id         VARCHAR,
  buyer_id         VARCHAR,
  amount           BIGINT,            -- minor units
  currency         CHAR(3),
  status           VARCHAR,           -- CREATED|PROCESSING|REQUIRES_ACTION|SUCCEEDED|FAILED|REFUNDED
  psp_reference    VARCHAR,           -- PSP's charge id
  version          INT,               -- optimistic locking for state transitions
  created_at, updated_at TIMESTAMP
)

idempotency_keys (
  key              VARCHAR PRIMARY KEY,
  request_hash     VARCHAR,           -- reject same key with different body
  response         JSONB,
  status           VARCHAR,           -- IN_PROGRESS | COMPLETED
  created_at       TIMESTAMP
)

accounts (
  account_id       VARCHAR PRIMARY KEY,   -- e.g. 'buyer_funding', 'seller:s_77', 'platform_fees', 'psp_clearing'
  type             VARCHAR,               -- asset | liability | revenue | expense
  currency         CHAR(3)
)

ledger_entries (                           -- append-only, never UPDATE/DELETE
  entry_id         BIGSERIAL PRIMARY KEY,
  txn_id           VARCHAR,                -- groups the legs of one transaction
  account_id       VARCHAR,
  direction        CHAR(1),                -- 'D' debit | 'C' credit
  amount           BIGINT,                 -- always positive
  currency         CHAR(3),
  payment_id       VARCHAR,
  created_at       TIMESTAMP
)

outbox (                                   -- events to publish, written in the same txn
  event_id         VARCHAR PRIMARY KEY,
  type             VARCHAR,
  payload          JSONB,
  published        BOOLEAN
)
```

| Data | Store | Why |
|---|---|---|
| Payments, idempotency keys, ledger, outbox | Relational DB, synchronous replication | Atomic multi-row writes; RPO 0 |
| Account balances | Derived from ledger (cached/snapshotted per account) | Ledger is the source of truth |
| Card data | **Not stored** — PSP vault holds it; we keep tokens | Shrinks PCI scope |
| PSP settlement files, bank statements | Object storage | Input to reconciliation; audit retention |
| Analytics / reporting | Warehouse fed by [CDC](../../../advanced/02-distributed-transactions/04-change-data-capture.md) | Keep heavy queries off the OLTP DB |

---

## High-level architecture

```
 ┌────────┐ checkout ┌───────────────┐ POST /payments  ┌──────────────────────────────┐
 │ Buyer  │────────► │ Order /       │───────────────► │ Payment service              │
 │ browser│          │ checkout svc  │ (Idempotency-Key)│ - idempotency check         │
 └───┬────┘          └───────▲───────┘                 │ - state machine             │
     │ card entered          │ payment.succeeded       │ - risk/fraud check (sync)   │
     │ in PSP hosted         │ event                   └──┬───────────────┬──────────┘
     │ fields → token        │                            │ 1 txn: payment│row + outbox
     ▼                       │                            ▼               │
 ┌────────┐          ┌───────┴───────┐            ┌───────────────┐       │
 │ PSP    │          │ Message queue │◄────────── │ Payments DB   │       │
 │ vault  │          │ / event bus   │  outbox    │ (SQL, sync    │       │
 └────────┘          └──┬─────────┬──┘  relay     │  replicas)    │       │
                        │         │               └───────────────┘       │
                        ▼         ▼                                       ▼
              ┌──────────────┐ ┌──────────────┐               ┌──────────────────────┐
              │ Ledger       │ │ Notification │               │ PSP gateway /        │
              │ service      │ │ / webhooks   │               │ payment executor     │
              │ (double-     │ │ to merchants │               │ - circuit breaker    │
              │  entry)      │ └──────────────┘               │ - retries + idem key │
              └──────┬───────┘                                └──────────┬───────────┘
                     ▼                                                   │ HTTPS
              ┌──────────────┐                                ┌──────────▼───────────┐
              │ Ledger DB    │                                │ External PSPs        │
              │ (append-only)│                                │ (Stripe, Adyen, ...) │
              └──────┬───────┘                                │ → card networks/banks│
                     │                                        └──────────┬───────────┘
                     ▼                                          webhooks │ settlement files
              ┌──────────────┐    ┌───────────────────┐                  ▼
              │ Payout       │    │ Reconciliation    │◄──── daily files from PSP & bank
              │ service      │    │ service (batch)   │
              │ (scheduled)  │    │ → mismatch queue  │──► finance ops dashboard
              └──────┬───────┘    └───────────────────┘
                     ▼
               Bank transfer to sellers
```

### Flow 1 — Pay-in (happy path)

1. Buyer enters card details in **PSP-hosted fields** (iframe/SDK). The PSP returns a **token**; raw card numbers never touch our servers.
2. Order service calls `POST /payments` with an `Idempotency-Key`.
3. Payment service inserts the idempotency key (`IN_PROGRESS`) and a `payments` row (`CREATED`) in one transaction. If the key exists, return the stored response instead.
4. Risk check (fraud rules/model). Status → `PROCESSING`.
5. PSP gateway calls the PSP's charge API **passing our payment_id as the PSP's idempotency key**, wrapped in a [circuit breaker](../../../advanced/05-microservices-patterns/03-circuit-breaker-and-bulkhead.md) with a timeout.
6. PSP responds `succeeded`. In **one DB transaction**: update payment → `SUCCEEDED` (with version check), store `psp_reference`, insert an outbox event `payment.succeeded`, complete the idempotency key.
7. Outbox relay publishes the event ([transactional outbox](../../../advanced/02-distributed-transactions/03-transactional-outbox.md)).
8. Ledger service consumes it and writes balanced entries (deduped by `payment_id` + event type). Order service marks the order paid.

### Flow 2 — Unknown outcome (timeout)

9. PSP call times out — we don't know if the card was charged. **Do not mark failed, do not blindly charge again.**
10. Status stays `PROCESSING`. A retry worker re-queries the PSP by our idempotency key/payment_id (or simply re-sends the charge with the **same** idempotency key, which the PSP dedupes).
11. The PSP's **webhook** may also arrive with the final state. Whichever arrives first wins via a guarded state transition (`UPDATE ... WHERE status='PROCESSING' AND version=?`); the second is a no-op.

### Flow 3 — Refund

12. `POST /refunds` (idempotent) → PSP refund API → on success, ledger writes the reverse entries (never deletes the original ones).

### Flow 4 — Payout

13. A scheduled job sums each seller's available balance from the ledger, creates a payout (ledger: debit seller payable, credit cash-in-transit), and calls the bank/PSP payout API idempotently. The bank's confirmation completes it.

### Flow 5 — Reconciliation (daily)

14. Download the PSP's settlement report and bank statement → match line-by-line against our payments and ledger → auto-resolve known patterns → push the rest to a finance ops queue.

---

## Deep dives

### 1. Idempotency and exactly-once charging

The worst bug in payments is a double charge. Retries come from everywhere: the buyer double-clicks, the order service retries a timeout, our worker retries the PSP call.

```
Client ──► Payment service ──► PSP
  retry ↺      retry ↺            ← every hop can retry, so every hop needs an idempotency key
```

| Layer | Mechanism |
|---|---|
| Client → payment service | `Idempotency-Key` header; store key + request hash + final response; replay returns the stored response |
| Concurrent duplicates | Unique constraint on key (or a [distributed lock](../../../advanced/01-consensus-and-coordination/04-distributed-locks.md) on payment_id); second caller sees `IN_PROGRESS` → 409 / wait |
| Payment service → PSP | Pass `payment_id` as the PSP's idempotency key — PSPs like Stripe support this |
| PSP → us (webhooks) | Dedupe by PSP event ID; state transitions are guarded and monotonic |
| Event consumers (ledger) | Dedupe by `(payment_id, event_type)` unique constraint |

This gives **exactly-once effects** on top of at-least-once delivery — see [exactly-once semantics](../../../advanced/02-distributed-transactions/05-exactly-once-semantics.md).

**Payment state machine** — only forward transitions allowed:

```
CREATED ──► PROCESSING ──► SUCCEEDED ──► (PARTIALLY_)REFUNDED
                │    ▲
                │    └── REQUIRES_ACTION (3-D Secure / OTP)
                └──► FAILED
```

### 2. Consistency across services: why not 2PC?

A payment touches our DB, the PSP, and the ledger. We can't run a distributed transaction across an external PSP.

| Option | Pros | Cons |
|---|---|---|
| [Two-phase commit](../../../advanced/02-distributed-transactions/01-two-phase-commit.md) | Atomic across participants | PSPs don't support it; blocking coordinator; poor availability ❌ |
| Dual write (DB, then publish to queue) | Simple | Crash between the two → lost or phantom event ❌ |
| **Local transaction + outbox + saga** ✅ | Each step atomic locally; events never lost; failures compensated | Eventual consistency between services; compensation logic |

The pay-in → ledger → payout chain is a [saga](../../../advanced/02-distributed-transactions/02-saga-pattern.md): each step commits locally and emits an event; if a later step fails (e.g. order can't be fulfilled), a **compensating action** runs (refund + reversing ledger entries). Money is never "rolled back" by deleting rows.

### 3. The double-entry ledger

*No separate note exists in the repo for this in depth — explained here.*

**Rule:** every transaction is recorded as **at least two entries** — debits on some accounts, credits on others — and **total debits = total credits**. Money is never created or destroyed inside the system, only moved between accounts. If the books don't sum to zero, there's a bug, and you know immediately.

Example: buyer pays ₹2,499 for a seller's item; platform takes a 10% fee.

```
txn_id: pay_5k2_capture
 ┌──────────────────────────┬─────────┬─────────┐
 │ Account                  │ Debit   │ Credit  │
 ├──────────────────────────┼─────────┼─────────┤
 │ psp_clearing (asset)     │ 2,499.00│         │  money PSP owes us
 │ seller_payable:s_77      │         │ 2,249.10│  we owe the seller
 │ platform_fee_revenue     │         │   249.90│  our cut
 ├──────────────────────────┼─────────┼─────────┤
 │ Total                    │ 2,499.00│ 2,499.00│  ✅ balanced
 └──────────────────────────┴─────────┴─────────┘

Later — PSP settles to our bank, minus their ₹50 fee:
   bank_cash        D 2,449.00
   psp_fee_expense  D    50.00
   psp_clearing     C 2,499.00          ← psp_clearing back to 0 for this payment
```

| Design choice | Recommendation |
|---|---|
| Mutability | **Append-only**. Errors are fixed with reversing entries, never UPDATE/DELETE (full audit trail; this is [event sourcing](../../../advanced/04-event-driven-architecture/02-event-sourcing.md) applied to money) |
| Atomicity | All legs of a `txn_id` inserted in **one DB transaction**; DB check / trigger or app check that they balance |
| Amounts | Integers in minor units + explicit currency; never floats. Multi-currency = separate accounts per currency + explicit FX entries |
| Balances | Computed as `SUM(credits) − SUM(debits)` per account (sign depends on account type); cache as periodic **balance snapshots** + entries since snapshot |
| Overdraft protection | For wallets: check balance and insert entries in one serializable transaction, or lock the account row (`SELECT ... FOR UPDATE`) |
| Scale | Partition by account; for a hot account (e.g. platform_fees), split into sub-accounts and sum on read |

Why not just a `balance` column? A single mutable number can't explain *how* it got there, can't be audited, and a lost update silently loses money. The ledger can always re-derive every balance.

### 4. Reconciliation

*No separate note exists in the repo for this in depth — explained here.*

Our records, the PSP's records and the bank's records are three independent systems; they **will** drift (timeouts with unknown outcomes, missed webhooks, PSP-side reversals, chargebacks, fee changes, bugs). Reconciliation is the safety net that catches what idempotency and sagas missed.

```
   Our payments + ledger            PSP settlement report         Bank statement
   (internal truth)                 (what PSP says happened)       (what money actually arrived)
            │                                  │                              │
            └──────────────┬───────────────────┘                              │
                           ▼                                                  │
                 Match by psp_reference / payment_id, amount, currency, date  │
                           │                                                  │
                           ├── matched ✅                                      │
                           ├── in ours, not PSP's  → stuck PROCESSING?        │
                           ├── in PSP's, not ours  → missed webhook / bug     │
                           └── amount mismatch     → fees, partial refund, FX │
                                                                              ▼
                 Match PSP payout batches  ◄──────────────────────►  bank deposits
```

| Mismatch type | Typical cause | Action |
|---|---|---|
| Charged at PSP, we show `PROCESSING`/`FAILED` | Timeout + lost webhook | Auto-fix: advance state, write ledger entries, fulfil or refund |
| We show `SUCCEEDED`, PSP has nothing | Bug, or PSP reversal | Investigate; usually manual |
| Amount differs | Fees, FX, partial capture | Rule-based auto-adjust entries; else manual |
| Payout batch ≠ bank deposit | Bank fees, delays, returned transfer | Wait a cycle, then escalate |

Practicalities:
- Run **daily** (PSP reports are usually daily); add intra-day checks for stuck `PROCESSING` payments (e.g. older than 15 min → query PSP).
- Classify mismatches; auto-resolve known categories; route the rest to a **finance ops queue** with full context.
- Corrections are **new ledger entries**, never edits.
- Track **unreconciled amount** and **age** as key metrics ([SLIs/SLOs](../../../advanced/06-reliability-and-observability/01-sli-slo-error-budgets.md)).

### 5. PSP integration and failures

| Concern | Approach |
|---|---|
| PSP slow / down | Timeouts, [circuit breaker](../../../advanced/05-microservices-patterns/03-circuit-breaker-and-bulkhead.md), separate thread pools per PSP (bulkhead) |
| Retry safety | Retry only with the **same idempotency key**; exponential backoff with jitter |
| Unknown outcome | Never assume failure — query status / wait for webhook / reconcile |
| PSP outage | Route **new** payments to a secondary PSP (multi-PSP routing); never re-route an in-flight payment with unknown status (could double-charge) |
| Webhook trust | Verify signature, re-fetch the object from the PSP API if in doubt |
| 3-D Secure / OTP | `REQUIRES_ACTION` state; redirect buyer; completion arrives via redirect + webhook |
| PCI compliance | Hosted fields/tokenization so card data never touches our servers |

---

## Scaling, bottlenecks & failures

| What breaks | Handling |
|---|---|
| **PSP latency/outage** | Circuit breaker, bulkheads, multi-PSP routing for new payments, async status checks |
| **Duplicate requests / retries** | Idempotency keys at every hop; unique constraints; guarded state transitions |
| **Lost events between services** | Transactional outbox; consumers dedupe |
| **Payment stuck in PROCESSING** | Sweeper job queries PSP; reconciliation as last resort |
| **DB primary failure** | Synchronous replica promotion — RPO 0 ([DR](../../../advanced/07-multi-region-and-scale/03-disaster-recovery-rpo-rto.md)) |
| **Region failure** | Prefer **active-passive** for the ledger (single writer avoids double spending), or partition accounts so each has one home region. See [active-active vs active-passive](../../../advanced/07-multi-region-and-scale/02-active-active-vs-active-passive.md) |
| **Hot ledger accounts** | Split into sub-accounts; batch entries for platform accounts |
| **Flash-sale spike** | Queue non-critical work (notifications, payouts); rate-limit per merchant; scale stateless services |
| **Growth beyond one DB** | Shard payments by merchant/payment_id and ledger by account; keep each transaction's legs on one shard where possible (or use distributed SQL) |
| **Bad deploy writing wrong entries** | Ledger invariant checks (sum = 0) alarm immediately; fix by reversing entries |

**Measure what matters:** payment success rate per PSP and card type, p99 latency, count of stuck payments, unreconciled amount. Alert on success-rate drops — often the first sign of a PSP problem.

---

## Trade-offs summary

| Decision | Chosen | Gave up |
|---|---|---|
| CAP stance | Consistency over availability for money | Some availability — reject rather than risk a wrong charge |
| Datastore | Relational DB with ACID + sync replication | Easy horizontal write scaling; extra write latency |
| Cross-service consistency | Outbox + saga + compensations | Immediate consistency across services (vs 2PC) |
| Ledger | Append-only double-entry | Simplicity of a balance column; more rows and storage |
| Retries | Idempotency keys at every hop | Extra storage and a lookup per request |
| Unknown PSP outcomes | Hold in `PROCESSING`, resolve asynchronously | Instant definitive answer to the buyer |
| Card data | Tokenize via PSP | Control over card vault; PSP lock-in (mitigated by multi-PSP tokens/network tokens) |
| Multi-region | Active-passive (or single home per account) | Write latency for far-away users; slower failover |
| Reconciliation | Daily batch + intra-day sweeper | Real-time detection of every mismatch |

---

## Interview checklist

- Say up front: **correctness > availability > latency**; volume is modest (~1k TPS peak).
- Use **integer minor units**; never floats.
- **Idempotency keys** at every hop (client → us, us → PSP, webhooks, consumers); explain the stored-response pattern.
- **Payment state machine** with guarded, forward-only transitions.
- Handle **unknown outcomes** after timeouts — query, webhook, never blind retry with a new key.
- Card data via **PSP tokenization** (PCI scope).
- Why **not 2PC**; use **local transaction + transactional outbox + saga** with compensating refunds.
- **Double-entry ledger**: balanced, append-only, reversing entries, balances derived from entries.
- **Reconciliation** against PSP and bank reports; classify and route mismatches.
- PSP resilience: **circuit breaker, bulkhead, multi-PSP routing**.
- RPO 0, active-passive for the ledger, monitoring success rate and unreconciled amounts.
