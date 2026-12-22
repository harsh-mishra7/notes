# Problem Statement: Chat System

## Overview
Design a chat application supporting one-to-one and group messaging, like WhatsApp or Slack.

## Functional Requirements
- 1:1 messaging and group chat (up to 500 members)
- Online/offline presence indicator
- Messages delivered in real time to online users and stored for offline users
- Message history with pagination
- Delivery and read receipts
- Optional: media attachments

## Non-Functional Requirements
- 50M daily active users, 1M+ concurrent connections
- Message delivery latency < 500 ms for online users
- Messages in a conversation are strictly ordered
- No message loss; messages are durable
- Multi-device sync for the same user
- Availability 99.99%
