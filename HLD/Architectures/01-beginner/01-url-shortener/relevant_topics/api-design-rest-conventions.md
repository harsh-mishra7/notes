# API Design: REST Conventions for a URL Shortener

## Rules of thumb
- **Resources are nouns, HTTP methods are verbs.** `POST /urls`, not `POST /generate_url`.
- **Version the API**: `/api/v1/...`, so you can change the contract later without breaking clients.
- **Keep user-facing links separate from the management API.**
  - Redirect: `GET https://short.ly/{code}` (root path, as short as possible)
  - Management: `https://short.ly/api/v1/...` (or `api.short.ly`)
- **The status code tells the client what happened.** Use the specific code, not 200 for everything.
- **Document the error responses**, not just the happy path.

## Final API

### 1. Create a short URL
```
POST /api/v1/urls
Authorization: Bearer <api_key>          (identifies the owner, enables rate limiting)

{
  "long_url":     "https://example.com/very/long/path",   // required
  "custom_alias": "diwali-sale",                          // optional
  "expires_at":   "2027-01-01T00:00:00Z"                  // optional, ISO-8601 UTC
}
```
**Success: `201 Created`**
```json
{
  "short_code": "aB3xK9",
  "short_url":  "https://short.ly/aB3xK9",
  "long_url":   "https://example.com/very/long/path",
  "created_at": "2026-10-26T10:00:00Z",
  "expires_at": "2027-01-01T00:00:00Z"
}
```
| Error | When |
|-------|------|
| `400 Bad Request` | Invalid/malformed long URL, alias has bad characters, expiry is in the past |
| `401 Unauthorized` | Missing or invalid API key |
| `409 Conflict` | Custom alias already taken |
| `422 Unprocessable Entity` | (Alternative to 400) URL is on a blocklist (phishing/malware) |
| `429 Too Many Requests` | Rate limit exceeded |

### 2. Redirect
```
GET /{short_code}
```
| Response | When |
|----------|------|
| `302 Found` + **`Location: <long_url>`** header | Link exists and is active |
| `404 Not Found` | Code never existed |
| `410 Gone` | Link expired or was deleted |

> The browser follows the **`Location` header**. A JSON body like `{ "long_url": ... }` is ignored, so it is **not** how a redirect works.

### 3. Analytics (from the requirement "basic click analytics")
```
GET /api/v1/urls/{short_code}/stats
→ 200 { "short_code": "aB3xK9", "total_clicks": 1520, "last_clicked_at": "..." }
```

### 4. Delete (optional, nice to mention)
```
DELETE /api/v1/urls/{short_code}   → 204 No Content
```

## Design questions to have answers for
- **Expiry format:** an absolute timestamp (`expires_at`, ISO-8601 UTC) is unambiguous. A relative TTL (`ttl_seconds`) is easier for clients. Pick one and say why. Without either, the link defaults to the 5-year retention requirement.
- **Idempotency:** if the same long URL is submitted twice, return the **same** code or a **new** one?
  - New code each time: simpler, and each user gets their own analytics.
  - Same code: saves storage, but needs a lookup by long_url (an extra index), and analytics get shared between users.
  - A common answer: dedupe per user, not globally.
- **Alias validation:** allowed characters `[a-zA-Z0-9_-]`, a length limit (for example 4–30), reserved words blocked (`api`, `admin`, `login`, ...), and case sensitivity defined.
- **Long URL validation:** must be `http`/`https`, max length (~2048), checked against a malware/phishing blocklist, and no links to our own domain (redirect loops).
- **Auth:** anonymous creation is allowed but rate-limited by IP. Authenticated users get higher limits and can view stats and delete links.

## Common mistakes
- ❌ A verb in the URL (`/generate_url`)
- ❌ The redirect endpoint under `/api/...`, which makes the "short" URL longer
- ❌ Putting the long URL in the redirect's JSON body instead of the `Location` header
- ❌ Returning `200` with no body from the create call, so the client never gets the short URL
- ❌ Only designing the happy path, with no error codes
