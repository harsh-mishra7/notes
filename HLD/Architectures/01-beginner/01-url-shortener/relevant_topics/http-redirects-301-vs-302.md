# HTTP Redirects: 301 vs 302 (and 307/308)

## What is a redirect?
The server responds with a **3xx status code** and a **`Location` header**. The browser then automatically makes a new request to the URL in `Location`.

```
GET /aB3xK9 HTTP/1.1
Host: short.ly

HTTP/1.1 302 Found
Location: https://www.example.com/some/very/long/path?with=params
```

The response has no useful body. The browser just follows the `Location` header.

## The status codes

| Code | Name | Permanent? | Cached by browser? | Method preserved on redirect? |
|------|------|-----------|--------------------|-------------------------------|
| **301** | Moved Permanently | Yes | **Yes**, often indefinitely | No (POST may become GET) |
| **302** | Found (temporary) | No | No (unless cache headers say so) | No (POST may become GET) |
| **307** | Temporary Redirect | No | No | **Yes** |
| **308** | Permanent Redirect | Yes | Yes | **Yes** |

For a URL shortener the redirect always comes from a `GET` (someone clicks a link), so method preservation rarely matters. **301 vs 302 is the real choice.**

## 301 – Moved Permanently
- The browser **caches** the mapping `short.ly/aB3xK9 → long URL`.
- On later clicks, the browser **goes straight to the long URL without calling our server**.
- **Pros:** less load on our servers and faster redirects for repeat visitors.
- **Cons:**
  - **Analytics break**: repeat clicks never reach us, so the click counts are wrong.
  - **Expiry/updates break**: if a link expires or its target changes, browsers that cached it keep redirecting to the old target.
  - Hard to undo: you can't "uncache" a 301 from users' browsers.
- SEO: search engines transfer ranking ("link juice") to the target URL.

## 302 – Found (temporary)
- The browser **does not cache** the mapping by default, so **every click hits our server**.
- **Pros:** accurate click analytics, link expiry and deletion work, and the target can be changed later.
- **Cons:** more traffic to our servers, and every click pays one extra round trip to us.

## Which one for a URL shortener?
| Priority | Choose |
|----------|--------|
| Analytics, expiry, editable links (most real products: bit.ly, etc.) | **302** |
| Minimal server load, links never change, no analytics needed | **301** |

**Interview answer:** *"Our requirements include click analytics and link expiry, so I'd use **302**. With a 301 the browser caches the redirect, repeat clicks never reach us, and both features break. The cost is higher read traffic, which we handle with caching (Redis/CDN) on our side."*

> Middle ground: a 301 with a `Cache-Control: max-age=N` header limits how long browsers cache it, but analytics during that window are still lost.

## Common interview mistakes
- ❌ Returning a 301/302 from the **create** API (`POST /generate_url`). The create API should return **`201 Created`** with the short URL in a JSON body:
  ```json
  { "short_url": "https://short.ly/aB3xK9", "long_url": "...", "expires_at": "..." }
  ```
  Redirect codes belong only on the **`GET /{short_code}`** endpoint.
- ❌ Choosing 301 "because it's faster" without mentioning that it breaks analytics and expiry.
- ❌ Forgetting the `Location` header.

## Related status codes worth knowing
- **404 Not Found**: the short code doesn't exist.
- **410 Gone**: the link existed but has **expired** or been deleted (more precise than a 404).
- **409 Conflict**: the requested **custom alias is already taken** (on POST).
- **429 Too Many Requests**: the rate limiter rejected the request.
