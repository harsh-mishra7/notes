# API Versioning and Contracts

## Brief

**API versioning and contracts are how a service changes its API without breaking the clients that already depend on it.**

Once an API has consumers — mobile apps you can't force-update, other teams' services, outside partners — every change is risky. Rename a field and somebody's code crashes. The safest path is to make only **backward-compatible** changes, and when you truly must break something, ship it as a **new version** and retire the old one slowly.

**Contracts** make this safe in practice: schemas (OpenAPI, Protobuf, Avro) define the shape of data, schema registries reject incompatible changes, and **consumer-driven contract tests** catch breakage in CI before it reaches production.

---

## The problem: you can't deploy everyone at once

In a monolith, renaming a field is a single commit: change the code and all callers together. In a distributed system, the producer and consumers deploy separately.

```
Monday:  Users service renames  "name"  →  "full_name"   and deploys

         Orders service (still expects "name")   ──► reads null → crashes ❌
         iOS app v3.2 (on 2M phones)              ──► shows blank names ❌
         Partner integration                      ──► breaks silently ❌
```

There is **always** a window where old and new versions of different services run side by side — during every rolling deploy, and for months for mobile apps. Your API must work across that window.

---

## The analogy that makes it click

**An API is like the electrical socket in your wall.**

- Adding a USB port next to the socket is fine — old plugs still work. (**Non-breaking: add things.**)
- Changing the socket shape breaks every appliance in the house. (**Breaking change.**)
- When a country really does change its standard, it doesn't rip out old sockets overnight. It installs new ones alongside, sells adapters, and phases the old ones out over years. (**New version + deprecation period.**)

---

## The vocabulary

| Term | Meaning |
|---|---|
| **Contract** | The agreed shape and behaviour of an API: endpoints, fields, types, errors. |
| **Breaking change** | A change that can make an existing, correct client fail. |
| **Backward compatible** | **New** server/schema works with **old** clients/data. |
| **Forward compatible** | **Old** server/reader can handle data from **newer** writers (ignores what it doesn't know). |
| **Schema evolution** | Changing a data schema over time while staying compatible. |
| **Schema registry** | A service that stores schemas and checks new versions for compatibility. |
| **Consumer-driven contract** | Consumers publish what they need from a provider; the provider tests against it. |
| **Deprecation** | Announcing a feature will be removed, with a timeline. |

---

## Breaking vs non-breaking changes

| Change | Breaking? | Why |
|---|---|---|
| Add a new endpoint | ✅ Safe | Nobody calls it yet. |
| Add an **optional** request field | ✅ Safe | Old clients just don't send it. |
| Add a response field | ✅ Safe* | *If clients ignore unknown fields (they should — "tolerant reader"). |
| Add a new enum value in a response | ⚠️ Risky | Clients with a strict `switch` may crash on an unknown value. |
| Remove or rename a field | ❌ Breaking | Clients reading it get nothing. |
| Change a field's type (`"42"` → `42`) | ❌ Breaking | Parsing fails. |
| Make an optional request field **required** | ❌ Breaking | Old clients don't send it → 400. |
| Change meaning (price in dollars → cents) | ❌ Breaking | Worst kind — no error, just wrong data. |
| Change status codes or error format | ❌ Breaking | Client error handling stops working. |
| Tighten validation (max length 255 → 100) | ❌ Breaking | Previously valid requests are rejected. |

The guiding rule (Postel's law, applied carefully): **be strict in what you send, tolerant in what you accept.** Clients should ignore unknown fields; servers should never remove what they've promised.

### The expand–contract pattern

To rename `name` → `full_name` without a new version:

```
1. EXPAND    server returns BOTH  "name" and "full_name"
2. MIGRATE   update every consumer to read "full_name"  (track who still uses "name")
3. CONTRACT  once nobody reads "name", remove it
```

Slow, but nothing ever breaks. The same idea applies to database columns.

---

## Versioning styles (for HTTP APIs)

When a breaking change is unavoidable, you publish a new version. See [API Styles](../../basics/02-client-server-and-apis/02-api-styles.md) for REST/gRPC/GraphQL basics.

| Style | Example | ✅ Pros | ❌ Cons |
|---|---|---|---|
| **URL path** | `GET /v2/users/42` | Obvious, easy to route at the gateway, easy to test in a browser, cache-friendly | "Same resource" has many URLs; tends to version the whole API at once |
| **Query parameter** | `GET /users/42?version=2` | Easy to add | Easy to forget; messy with caching |
| **Custom header** | `API-Version: 2024-06-01` | Clean URLs; can version per request | Hidden — harder to test and debug; caches need `Vary` |
| **Media type (content negotiation)** | `Accept: application/vnd.myapp.v2+json` | Most "RESTful"; can version per resource | Least discoverable; more tooling effort |

In practice:

- **URL versioning** is the most common for public APIs (simple wins).
- **Stripe** uses **date-based versions** (`Stripe-Version: 2024-06-20`): each account is pinned to the version it started with, and the server translates responses through a chain of version "transformations" — old clients keep working indefinitely while new features land.
- **GraphQL** typically avoids versions altogether: add new fields, mark old ones `@deprecated`, and track usage per field.
- **gRPC/Protobuf** uses the package name for major versions (`myapp.users.v1`, `myapp.users.v2`) and relies on schema evolution rules for everything else.

Only bump the version for **breaking** changes. Additive changes go into the current version.

---

## Schema evolution for binary formats

Internal services and event streams often use binary formats. Their compatibility rules are what make independent deploys possible.

### Protobuf: field numbers are the contract

```protobuf
message User {
  int64  id         = 1;
  string name       = 2;
  string email      = 3;
  // field 4 was "phone", removed
  reserved 4;
  reserved "phone";
  string avatar_url = 5;   // new field, new number
}
```

- On the wire, Protobuf identifies fields by **number**, not name. Renaming a field is wire-safe (though it breaks JSON mapping and generated code).
- **Never reuse or change a field number.** An old client would interpret the new data as the old field.
- Removing a field? Mark its number (and name) `reserved` so nobody reuses it by accident.
- Unknown fields are skipped by old readers → **forward compatible**. Missing fields get default values → **backward compatible**.
- In proto3, all fields are effectively optional; avoid `required` (proto2) — it makes removal impossible.

### Avro: schemas on both sides

Avro data carries no field names or tags; the reader needs the **writer's schema** to decode it, then resolves it against its own **reader's schema** by field name.

- Adding a field is safe **only if it has a default** (so a new reader can fill it when reading old data).
- Removing a field is safe if it had a default (so old readers can fill it in).
- Because the writer's schema is required, Avro is almost always paired with a **schema registry**.

### Schema registry

```
Producer ── "register schema v3 for topic orders" ──► Schema Registry
                                                        │ compatibility check
                                                        │ (BACKWARD / FORWARD / FULL)
                                                  ✅ ok → returns schema ID 17
                                                  ❌ incompatible → rejected, deploy fails

Producer writes:  [ magic byte | schema ID 17 | Avro bytes ]  ──► Kafka
Consumer reads ID 17 ──► fetches schema from registry (cached) ──► decodes
```

| Mode | Guarantee | Upgrade order |
|---|---|---|
| **BACKWARD** (Confluent default) | New schema can read data written with the previous one | Upgrade **consumers** first |
| **FORWARD** | Previous schema can read data written with the new one | Upgrade **producers** first |
| **FULL** | Both | Any order |
| `*_TRANSITIVE` | Checked against **all** earlier versions, not just the last | — |

Confluent Schema Registry supports Avro, Protobuf, and JSON Schema; AWS Glue Schema Registry and others offer similar checks. This matters a lot for [Kafka](../04-event-driven-architecture/01-kafka-internals.md) and [Event Sourcing](../04-event-driven-architecture/02-event-sourcing.md), where old events may be re-read years later.

---

## Consumer-driven contract tests (Pact)

Schemas tell you the **shape** is compatible. They don't tell you whether a provider change breaks what a specific consumer actually **uses**. End-to-end tests could, but they're slow and flaky across many services. Contract tests sit in between.

```
1. CONSUMER TEST (Orders team)
   Orders' tests run against a Pact mock of Users:
   "When I GET /users/42, I expect 200 with { id: number, name: string }"
        │
        ▼ generates a contract file (the "pact")
2. PUBLISH  ──►  Pact Broker  (stores pacts for every consumer/version)
        │
        ▼
3. PROVIDER VERIFICATION (Users team's CI)
   Replays every consumer's expected requests against the real Users service
   and checks the responses match.
        │
        ├── ✅ all pass → safe to deploy
        └── ❌ Orders still needs "name" → build fails BEFORE production
4. "can-i-deploy" check: is this version compatible with what's in prod?
```

Why it works well:

- The provider learns **exactly which fields are used by whom**, so unused fields can be removed with confidence.
- Each team tests independently and fast — no shared environment with 30 services running.
- It only checks what consumers declared, so it complements (not replaces) schemas and a few end-to-end smoke tests.

Spring Cloud Contract is a similar tool in the Java world; for gRPC and events, schema-registry compatibility checks and tools like `buf breaking` play a similar role.

---

## The deprecation process

Breaking changes need a plan, not just a new endpoint.

```
Announce ──► Mark deprecated ──► Measure usage ──► Nudge laggards ──► Brownouts ──► Remove
 (changelog,   (docs + response     (per client     (emails,          (fail for        (when usage
  timeline)     headers)             / API key)      dashboards)       short windows)   ≈ 0, or date)
```

- **Signal in the response**: the `Deprecation` and `Sunset` HTTP headers (Sunset is RFC 8594) tell clients when the endpoint goes away, plus a `Link` to migration docs.
- **Measure before removing.** Log which clients (API keys, service names, app versions) still call the old version.
- **Brownouts**: deliberately fail the old version for a few minutes at scheduled times so forgotten clients notice before the real shutdown.
- **Give enough time**: weeks for internal services, many months (or more) for public APIs and mobile apps.
- **Mobile apps**: you can't update installed apps, so keep old versions alive or use a **minimum supported version** check that prompts users to upgrade.

---

## Where it's used

| System | Approach |
|---|---|
| **Stripe** | Date-based versions pinned per account; internal transformation layers keep old versions working. |
| **GitHub** | REST API uses a date-based `X-GitHub-Api-Version` header; GraphQL API evolves by deprecating fields. |
| **Google APIs** | Major version in the path/package (`v1`, `v2`), with design guides forbidding breaking changes within a version. |
| **Kafka + Confluent Schema Registry** | Compatibility rules enforced on every schema registration. |
| **Pact** | Consumer-driven contract testing across many languages, with a Pact Broker. |

---

## Gotchas

- **Versioning is not a licence to break things.** Every live version is code you must maintain, test, and secure. Aim for few versions.
- **"Non-breaking" depends on clients.** Adding a field breaks clients that do strict deserialisation (fail on unknown properties). Document the tolerant-reader expectation.
- **Behavioural changes are breaking too**, even if the schema is identical (new default sort order, new rate limits, different error codes).
- **Events live longer than APIs.** A consumer may replay events written years ago — design event schemas for long-term compatibility.
- **Don't version the database schema through the API.** Keep internal models separate from public contracts so refactors don't leak out.
- Related: [Monolith vs Microservices](./01-monolith-vs-microservices.md) (why independent deploys need this), [Service Mesh](./04-service-mesh.md) (header-based routing to versions).
