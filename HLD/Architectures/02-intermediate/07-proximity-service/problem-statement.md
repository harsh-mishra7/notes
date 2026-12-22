# Problem Statement: Proximity Service

## Overview
Design a service like Yelp's nearby search that finds businesses within a given radius of a location.

## Functional Requirements
- Search businesses by latitude/longitude and radius
- Filter by category and rating
- Business owners can add, update, and delete listings
- Users can view a business's details
- Results are returned sorted by distance

## Non-Functional Requirements
- 100M DAU; 200M businesses
- Search latency p99 < 200 ms
- Read-heavy; reads vastly outnumber writes
- Business updates may take up to a day to appear in search
- High availability and scalability across regions
