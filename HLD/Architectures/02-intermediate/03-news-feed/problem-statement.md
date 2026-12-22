# Problem Statement: News Feed

## Overview
Design the news feed of a social network where users see posts from people they follow.

## Functional Requirements
- Users publish posts (text, images)
- Users follow and unfollow other users
- Home feed shows posts from followed users in ranked/reverse-chronological order
- Feed supports pagination / infinite scroll
- Likes and comments on posts

## Non-Functional Requirements
- 300M DAU; each user opens the feed ~10 times per day
- Feed load latency p99 < 500 ms
- A new post appears in followers' feeds within a few seconds
- Handle celebrity accounts with millions of followers
- Eventual consistency is acceptable; availability is prioritized
