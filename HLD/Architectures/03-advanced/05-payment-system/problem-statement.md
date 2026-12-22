# Problem Statement: Payment System

## Overview
Design a payment backend that lets merchants charge customers, similar to Stripe.

## Functional Requirements
- Merchants create payments/charges for customers
- Integrate with external payment processors/banks
- Track payment status (pending, succeeded, failed, refunded)
- Support refunds
- Webhook notifications to merchants
- Reconciliation with external records

## Non-Functional Requirements
- 1M transactions per day; peaks of 1000+ TPS
- Exactly-once effect: never double-charge, even on retries or failures
- Strong consistency and a full audit trail
- Durable; no transaction record is ever lost
- Security and compliance (e.g. PCI-DSS); never store raw card data carelessly
- Handle external processor timeouts and failures gracefully
