# Problem Statement: Ride Hailing (Uber)

## Overview
Design a ride-hailing platform that matches riders with nearby drivers in real time.

## Functional Requirements
- Rider requests a ride from pickup to destination and sees fare estimate
- System finds and matches a nearby available driver
- Drivers continuously share location; rider tracks the driver live
- Driver accepts/rejects requests
- Trip lifecycle: requested, matched, in-progress, completed, cancelled
- Payment and ratings after the trip

## Non-Functional Requirements
- 1M drivers and 10M riders; 1M concurrent rides at peak
- Location updates every ~4 seconds per active driver
- Matching latency < 10 seconds
- A driver must never be assigned to two rides at once
- High availability; degrade gracefully during surges
- Fare and trip data must be durable and consistent
