# Capacity Estimation for a URL Shortener

## Why estimate?
Estimates are not about exact math. They tell you **which parts of the design need attention**.
Round heavily, aim for the right **order of magnitude**, and spend 2–3 minutes on it in an interview.

**Order:** do the estimates any time **before the architecture**. The API doesn't depend on the numbers, but the architecture does.

## Handy numbers
| Quantity | Exact | Use in math |
|----------|-------|-------------|
| Seconds in a day | 86,400 | **~10⁵** |
| Seconds in a month | ~2.6M | **~2.5 × 10⁶** |
| Seconds in a year | ~31.5M | **~3 × 10⁷** |
| 1 KB / 1 MB / 1 GB / 1 TB | | 10³ / 10⁶ / 10⁹ / 10¹² bytes |
| Million / Billion / Trillion | | 10⁶ / 10⁹ / 10¹² |

## Inputs (from the problem statement)
- 100M new URLs per month
- Read:write ratio = 100:1
- Links stored for 5 years

## The four estimates this design needs

### 1. Traffic (QPS)
```
Writes = 100M / month ÷ 2.5M s/month   ≈ 40 writes/s
Reads  = 40 × 100                       ≈ 4,000 reads/s
Peak   = ~2–3× average                  ≈ 10k reads/s   (a viral link can spike far higher on ONE key)
```
**What it tells us:** writes are tiny and one DB handles them easily. **Reads dominate**, so the design effort goes into the redirect path (caching, read replicas).

### 2. Storage
```
Records = 100M × 12 months × 5 years    = 6B URLs

Per record:
  short_code     7 B
  long_url     ~100 B (can be up to ~2 KB)
  user_id, created_at, expires_at  ~25 B
  + indexes / DB overhead
  → round to ~500 B

Total = 6B × 500 B                      = 3 TB   (×3 replicas ≈ 9 TB)
```
**What it tells us:** 3 TB is too large for comfort on one machine over the long term, so **plan for sharding**, or pick a DB that shards easily (key-value store). The data is simple key → value lookups, which also points to a key-value store.

### 3. Short code length
Base62 alphabet = `a–z, A–Z, 0–9` = 62 characters.

| Length | Possible codes | Fraction used by 6B URLs |
|--------|----------------|--------------------------|
| 6 | 62⁶ ≈ 57B | ~10% → about 1 in 10 random guesses hits a real link ❌ |
| **7** | **62⁷ ≈ 3.5T** | **~0.2% → about 1 in 600** ✅ |
| 8 | 62⁸ ≈ 218T | tiny, but every link is longer than it needs to be |

**What it tells us:** use **7 characters**. Six characters technically fit 6B URLs, but the space would be so full that codes are easy to guess, which breaks "unpredictable enough".

### 4. Cache memory
Use the **80/20 rule**: 20% of URLs get 80% of the traffic, so cache the hot 20%.
```
Reads per day  = 4,000 × 10⁵            ≈ 400M requests/day
Cache 20%      = 0.2 × 400M × 500 B     ≈ 40 GB
```
This is an **upper bound**. Many requests hit the same URLs, so the set of unique hot URLs is smaller.

**What it tells us:** ~40 GB fits in **one or a few Redis nodes**. Caching is cheap here, and it's how we meet **p99 < 100 ms**.

## Summary (put this on the diagram)
| Metric | Value | Design impact |
|--------|-------|---------------|
| Writes | ~40/s | Not a bottleneck |
| Reads | ~4k/s avg, ~10k/s peak | Read-heavy, so add a cache and read replicas |
| Storage | 6B rows, ~3 TB | Plan for sharding / a key-value store |
| Code length | 7 chars base62 | Room for 3.5T codes, hard to guess |
| Cache | ~40 GB | Fits in a small Redis cluster |

## What we skip (and why)
- **Bandwidth:** ~4k req/s × ~500 B ≈ 2 MB/s. Too small to affect any decision.
- **Server count:** depends on hardware assumptions. Saying "stateless app servers behind a load balancer, scale horizontally" is enough.

## Interview answer
*"100M writes a month is about 40 writes per second, and with a 100:1 ratio that's about 4k reads per second, so the system is heavily read-dominated. Over 5 years that's 6 billion URLs at roughly 500 bytes each, about 3 TB, so I'll plan for sharding. 62⁷ gives 3.5 trillion codes, so 7 characters leaves plenty of room and keeps codes hard to guess. Caching the hot 20% of daily traffic is about 40 GB, which fits easily in Redis."*

## Common mistakes
- ❌ Spending 10 minutes on exact arithmetic. Round everything to powers of 10.
- ❌ Computing numbers and never using them. Every estimate should lead to a design decision.
- ❌ Choosing 6 characters because "57B > 6B". It fits, but codes become guessable.
- ❌ Forgetting replication when talking about total storage.
