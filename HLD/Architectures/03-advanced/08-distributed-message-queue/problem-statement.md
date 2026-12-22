# Problem Statement: Distributed Message Queue

## Overview
Design a distributed message queue like Kafka or SQS that decouples producers and consumers.

## Functional Requirements
- Producers publish messages to topics/queues
- Consumers subscribe and receive messages
- Messages are persisted until consumed or retention expires
- Consumer groups share the load of a topic
- Support message replay from an offset (optional)
- Acknowledgements and retries for failed processing

## Non-Functional Requirements
- Millions of messages per second; throughput in GB/s
- End-to-end latency in milliseconds
- Durable: no acknowledged message is lost
- Ordering guarantee within a partition/queue (define scope)
- Scale horizontally; tolerate broker failures
- Define delivery semantics: at-most-once, at-least-once, exactly-once
