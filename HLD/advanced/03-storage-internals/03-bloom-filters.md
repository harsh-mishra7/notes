# Bloom Filters

## Brief

**A Bloom filter is a tiny, memory-efficient data structure that tells you whether an item is *definitely not* in a set or *probably* in it.**

It's a bit array plus a few hash functions. It never stores the items themselves, so it can represent millions of keys in a few megabytes. The price: it sometimes says "maybe yes" when the answer is actually no (**false positive**). But it **never** says "no" when the answer is yes (**no false negatives**).

That one-sided guarantee is exactly what you want in front of something expensive: if the filter says "no," skip the disk read, the network call, or the database query entirely.

---

## The problem: expensive lookups for things that don't exist

An [LSM-tree](01-b-trees-vs-lsm-trees.md) database has 50 SSTable files on disk. A read for `user:9921` has to check them newest-to-oldest until it finds the key.

```
Without a filter:

  GET user:9921
    SSTable 50 → disk read → not here
    SSTable 49 → disk read → not here
    ...
    SSTable 3  → disk read → found ✅       47 wasted disk reads ❌

  GET user:does-not-exist
    all 50 SSTables → 50 disk reads → not found     ❌❌

With a Bloom filter per SSTable (kept in RAM):

  GET user:9921
    filter 50: "definitely not" → skip
    filter 49: "definitely not" → skip
    ...
    filter 3:  "maybe"          → disk read → found ✅    ~1 disk read
```

Checking a Bloom filter is a few hash computations in memory — nanoseconds. A disk read is microseconds to milliseconds.

---

## The analogy that makes it click

**A nightclub bouncer with a smudged stamp list.**

Instead of a full guest list, the bouncer has a card with 100 numbered boxes. When a guest registers, their name is turned into 3 box numbers and those boxes get ticked.

At the door, the bouncer computes your 3 box numbers:
- **Any box unticked?** You definitely never registered. Rejected — no need to check the real list. ✅
- **All 3 ticked?** You *probably* registered — but those ticks could have come from other people's names. So go check the real list.

The card never lets a registered guest get turned away, but occasionally sends a stranger to the real list for a double-check.

---

## The vocabulary

| Term | Meaning |
|---|---|
| **m** | Number of bits in the array. |
| **n** | Number of items inserted. |
| **k** | Number of hash functions. |
| **Bits per key** | m / n — the main sizing knob. |
| **False positive (FP)** | Filter says "maybe present" but the item was never added. |
| **False negative** | Filter says "absent" but item was added. **Impossible** in a standard Bloom filter. |
| **FP rate (p)** | Probability of a false positive for an item not in the set. |

---

## How it works

### Insert

Start with all bits = 0. To add an item, hash it with k functions, and set those k bit positions to 1.

```
m = 16 bits, k = 3

empty:          0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0
                0 1 2 3 4 5 6 7 8 9 ...       15

add "cat":  h1=2, h2=7, h3=13
                0 0 1 0 0 0 0 1 0 0 0 0 0 1 0 0

add "dog":  h1=4, h2=7, h3=11      (bit 7 already 1 — fine)
                0 0 1 0 1 0 0 1 0 0 0 1 0 1 0 0
```

### Lookup

Hash the item the same way and check those k bits.

```
check "cat":  bits 2, 7, 13  → 1,1,1 → "probably yes"      (true positive)
check "fox":  bits 3, 7, 11  → 0,1,1 → "DEFINITELY NO"     (bit 3 is 0)
check "owl":  bits 2, 4, 11  → 1,1,1 → "probably yes"      ❌ FALSE POSITIVE
                                         (bits set by cat and dog)
```

Why **no false negatives**: if an item was added, all its k bits were set to 1, and bits are never cleared. So the check will always find them set.

Why **false positives**: different items' bits overlap. As the array fills up with 1s, random items find all their bits set by coincidence.

In practice you don't need k independent hash functions — two good hashes combined as `h1 + i·h2` (double hashing) work well.

---

## Sizing: bits per key vs false-positive rate

The optimal number of hashes is `k ≈ (m/n) · ln 2`, and then the FP rate is about `p ≈ 0.6185^(m/n)`.

| Bits per key (m/n) | Best k | False-positive rate |
|---|---|---|
| 4.8 | 3 | ~10% |
| 9.6 | 7 | ~1% |
| 14.4 | 10 | ~0.1% |
| 19.2 | 13 | ~0.01% |

**The intuition to remember: ~10 bits per key gives ~1% false positives, and every extra ~4.8 bits per key cuts the FP rate by 10×.**

```
Example: 100 million keys, 1% FP
  100,000,000 × 9.6 bits ≈ 960 Mbit ≈ 120 MB
  vs storing the keys themselves (say 20 bytes each) = 2 GB
```

Notice the size depends only on **n** and **p** — not on how big the keys are. A 1 KB URL costs the same as an 8-byte ID.

**What goes wrong if you undersize:** insert more items than planned and the array fills with 1s. The FP rate climbs toward 100% and the filter becomes useless. Size for the expected maximum n.

| Too few hashes (k small) | Too many hashes (k large) |
|---|---|
| Each item sets few bits, but checks are weak | Array fills up faster |
| More false positives | More false positives + slower |

---

## Where it's used

| System | How it uses Bloom filters |
|---|---|
| **RocksDB, LevelDB** | Per-SSTable (or per-block) filter so point reads skip files that can't contain the key. RocksDB's default config is ~10 bits/key. |
| **Cassandra** | Per-SSTable Bloom filter, tunable via `bloom_filter_fp_chance` per table. |
| **HBase** | Row / row+column Bloom filters on HFiles. |
| **Akamai CDN** | Avoid caching "one-hit wonders": only cache an object on its *second* request, using a Bloom filter to remember first requests. Saves disk space for objects never requested again. |
| **Cache penetration defense** | Put all valid IDs in a Bloom filter in front of the cache + DB; requests for non-existent IDs are rejected without touching the database. See [Caching](../../basics/06-building-blocks/03-caching.md). |
| **Web crawlers** | "Have I already seen this URL?" for billions of URLs with small memory. |
| **Username / coupon checks** | Fast "definitely available" answer before hitting the DB. |
| **Redis (RedisBloom / Redis Stack)** | `BF.ADD`, `BF.EXISTS` commands for a shared Bloom filter. |
| **Postgres `bloom` extension** | Index type for equality checks across many columns. |
| **Distributed joins (Spark, warehouses)** | Build a filter from the small side of a join and ship it to skip non-matching rows early. |

---

## Variants

### Counting Bloom filter — supports delete

A plain Bloom filter can't delete: clearing a bit might erase evidence of another item that shares it (creating a false negative). A **counting** Bloom filter replaces each bit with a small counter (e.g. 4 bits).

```
insert → increment k counters
delete → decrement k counters
check  → all k counters > 0 ?
```

Cost: ~4× the memory. Counters can overflow if too small.

### Cuckoo filter — delete + better space at low FP rates

Stores a short **fingerprint** of each item in a hash table with two candidate buckets (cuckoo hashing). If both buckets are full, it kicks an existing fingerprint to its alternate bucket.

| | Bloom | Counting Bloom | Cuckoo |
|---|---|---|---|
| False negatives | ❌ Never | ❌ Never (if deletes are only of inserted items) | ❌ Never (same caveat) |
| Delete | ❌ | ✅ | ✅ |
| Space efficiency | Good | ❌ ~4× worse | ✅ Better than Bloom below ~3% FP |
| Lookup cost | k memory reads | k memory reads | ≤ 2 bucket reads |
| Insert can fail | No (just gets worse) | Counter overflow | ✅ Yes, when nearly full |

Others you'll hear: **quotient filters**, **xor filters** and **ribbon filters** (static sets, smaller than Bloom; RocksDB supports Ribbon), and **HyperLogLog** — a different probabilistic structure that *counts distinct items* rather than testing membership.

---

## Gotchas

- **Never use it as the source of truth.** "Maybe yes" must always be followed by a real check.
- **No delete in a standard Bloom filter.** For sets that change, rebuild periodically or use counting/cuckoo filters. LSM trees avoid this because SSTables are immutable — each file gets a fresh filter when written.
- **No listing items.** You can't get the members back out — it only answers yes/maybe.
- **Fixed capacity.** Plan for max n. Scalable Bloom filters (chains of growing filters) exist if n is unknown.
- **Useless for range queries.** `BETWEEN a AND z` can't be answered by hashing. RocksDB offers *prefix* Bloom filters for prefix scans only.
- **Hash quality matters.** Use fast non-cryptographic hashes (MurmurHash, xxHash). Poor hashes cluster bits and raise the FP rate.
- **Merging is easy, if sizes match.** Two filters with the same m and hashes can be OR-ed to represent the union.

---

## Trade-offs

| | Bloom filter | Hash set of keys |
|---|---|---|
| Memory | ✅ ~10 bits/key regardless of key size | ❌ Full key + overhead per entry |
| Answer | "No" or "maybe" | Exact |
| Delete | ❌ (without variants) | ✅ |
| Best for | Guarding expensive lookups where false positives only cost an extra check | When you need exact answers or the set is small |

Related: [B-Trees vs LSM Trees](01-b-trees-vs-lsm-trees.md) · [CDN](../../basics/06-building-blocks/04-cdn.md) · [Search Engines and Inverted Index](05-search-engines-and-inverted-index.md)
