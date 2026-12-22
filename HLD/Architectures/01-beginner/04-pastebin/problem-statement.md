# Problem Statement: Pastebin

## Overview
Design a service where users paste text/code and get a link to share it.

## Functional Requirements
- Users create a paste and receive a unique URL
- Anyone with the URL can view the paste
- Pastes can have an expiry (e.g. 10 min, 1 day, never)
- Optional: syntax highlighting language, private/unlisted pastes
- Optional: registered users can see their own pastes

## Non-Functional Requirements
- 1M new pastes per day; read:write ratio 5:1
- Paste size up to 10 MB
- Read latency p99 < 200 ms
- Highly durable storage; pastes must not be lost
- Availability 99.9%
- Expired pastes are cleaned up and storage cost stays bounded
