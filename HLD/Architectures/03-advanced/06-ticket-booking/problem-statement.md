# Problem Statement: Ticket Booking

## Overview
Design a ticket booking platform like Ticketmaster/BookMyShow for events and movies.

## Functional Requirements
- Browse and search events, venues, and showtimes
- View seat map and availability
- Select and temporarily hold seats during checkout
- Pay and receive confirmation
- Cancel booking and release seats
- Optional: waiting list

## Non-Functional Requirements
- Flash sales: 1M users competing for 50K seats simultaneously
- No double-booking of a seat, ever
- Seat holds expire automatically after a timeout
- Browsing is low latency and highly available
- Booking and payment must be consistent
- Fairness under extreme contention
