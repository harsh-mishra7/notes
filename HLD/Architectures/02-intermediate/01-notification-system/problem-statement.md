# Problem Statement: Notification System

## Overview
Design a system that sends notifications to users via push, SMS, and email on behalf of many internal services.

## Functional Requirements
- Support push notifications, SMS, and email channels
- Internal services trigger notifications through an API
- Users manage per-channel and per-type preferences and can opt out
- Support scheduled and templated notifications
- Track delivery status (sent, delivered, failed)

## Non-Functional Requirements
- 10M notifications per day with bursts of 10x
- Soft real-time: critical notifications delivered within seconds
- At-least-once delivery; avoid duplicates where possible
- Respect third-party provider rate limits and handle their failures with retries
- Highly available; one failing channel must not block others
