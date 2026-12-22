# Problem Statement: File Storage & Sync (Dropbox)

## Overview
Design a cloud file storage service that syncs files across a user's devices.

## Functional Requirements
- Upload, download, and delete files and folders
- Automatic sync across all of a user's devices
- Share files/folders with other users with permissions
- File version history and restore
- Offline edits sync when the device reconnects
- Handle conflicting edits

## Non-Functional Requirements
- 50M users; files up to 50 GB
- Reliable and durable: zero data loss
- Sync changes quickly (seconds) for small edits
- Minimize bandwidth and storage for large files with small changes
- Strong consistency for file metadata
- High availability
