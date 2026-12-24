# GraphQL API and REST vs GraphQL

## Table of Contents
1. [What is GraphQL?](#what-is-graphql)
2. [The Problems GraphQL Solves](#the-problems-graphql-solves)
3. [Core Concepts](#core-concepts)
4. [Operations: Query, Mutation, Subscription](#operations-query-mutation-subscription)
5. [How GraphQL Travels over HTTP](#how-graphql-travels-over-http)
6. [Resolvers and the N+1 Problem](#resolvers-and-the-n1-problem)
7. [REST vs GraphQL](#rest-vs-graphql)
8. [When to Use Which](#when-to-use-which)
9. [Quick Reference](#quick-reference)

---

## What is GraphQL?

GraphQL is a **query language for APIs** and a **runtime that executes those queries** on the server. Facebook built it in 2012 and open-sourced it in 2015.

The main idea: **the client describes exactly the data it wants, and the server returns exactly that shape, in one request.**

**Characteristics:**
- **Single endpoint**: Usually `POST /graphql`, for every operation
- **Strongly typed**: A schema defines every type, field, and operation
- **Client-driven**: The client chooses the fields, not the server
- **Hierarchical**: The response mirrors the shape of the query
- **Transport-agnostic**: Almost always HTTP, but the spec does not require it
- **Not a database**: It is a layer in front of your databases, services, or REST APIs

### A First Example

Request:

```graphql
query {
  user(id: "123") {
    name
    email
  }
}
```

Response:

```json
{
  "data": {
    "user": {
      "name": "Harsh",
      "email": "harsh@example.com"
    }
  }
}
```

The response has the same shape as the query, and contains only `name` and `email`, even if the `User` type has 30 other fields.

---

## The Problems GraphQL Solves

### 1. Over-fetching

The endpoint returns more data than the client needs.

```
GET /api/users/123
→ returns id, name, email, phone, address, createdAt, preferences, ...
```

A mobile screen that only shows the name still downloads everything.

### 2. Under-fetching

One endpoint does not return enough, so the client makes more calls.

```
GET /api/users/123              → user
GET /api/users/123/posts        → the user's posts
GET /api/posts/1/comments       → comments for post 1
GET /api/posts/2/comments       → comments for post 2
```

Four round trips (and it grows with the number of posts) for one screen.

### The GraphQL version

```graphql
query {
  user(id: "123") {
    name
    posts {
      title
      comments {
        text
      }
    }
  }
}
```

One request, one response, only the fields asked for.

---

## Core Concepts

### 1. Schema

The schema is the **contract** between client and server. It is written in SDL (Schema Definition Language).

```graphql
type User {
  id: ID!
  name: String!
  email: String
  posts: [Post!]!
}

type Post {
  id: ID!
  title: String!
  author: User!
}
```

### 2. Types

| Kind | Purpose | Example |
|------|---------|---------|
| **Scalar** | Leaf values | `Int`, `Float`, `String`, `Boolean`, `ID` |
| **Object** | A group of fields | `type User { ... }` |
| **Input** | Object passed as an argument | `input CreateUserInput { ... }` |
| **Enum** | Fixed set of values | `enum Role { ADMIN USER }` |
| **Interface** | Fields shared by several types | `interface Node { id: ID! }` |
| **Union** | One of several types | `union SearchResult = User \| Post` |

### 3. Type Modifiers

| Syntax | Meaning |
|--------|---------|
| `String` | Nullable string |
| `String!` | Non-null string |
| `[String]` | Nullable list of nullable strings |
| `[String!]!` | Non-null list of non-null strings |

### 4. Root Types

Every schema has up to three entry points:

```graphql
type Query {
  user(id: ID!): User
  users: [User!]!
}

type Mutation {
  createUser(input: CreateUserInput!): User!
}

type Subscription {
  postAdded: Post!
}
```

### 5. Introspection

The schema can be queried itself. This is what powers tools like GraphiQL, autocomplete, and code generation.

```graphql
query {
  __schema {
    types {
      name
    }
  }
}
```

> Introspection is often disabled in production so the full schema is not exposed publicly.

---

## Operations: Query, Mutation, Subscription

### 1. Query (read)

Equivalent to `GET` in REST. Fields in a query may be resolved in parallel.

```graphql
query GetUser($id: ID!) {
  user(id: $id) {
    name
    posts {
      title
    }
  }
}
```

Variables are sent separately:

```json
{ "id": "123" }
```

### 2. Mutation (write)

Equivalent to `POST`, `PUT`, `PATCH`, `DELETE`. Top-level mutation fields run **one after another**, in order.

```graphql
mutation CreateUser($input: CreateUserInput!) {
  createUser(input: $input) {
    id
    name
  }
}
```

A mutation also returns data, so the client can update its UI without a second request.

### 3. Subscription (real-time)

A long-lived connection where the server pushes data to the client. Usually runs over **WebSocket** (or Server-Sent Events).

```graphql
subscription {
  postAdded {
    id
    title
  }
}
```

### Other Query Features

**Aliases**: request the same field twice with different arguments.

```graphql
query {
  first: user(id: "1") { name }
  second: user(id: "2") { name }
}
```

**Fragments**: reusable sets of fields.

```graphql
fragment UserFields on User {
  id
  name
  email
}

query {
  user(id: "1") {
    ...UserFields
  }
}
```

**Directives**: include or skip fields conditionally.

```graphql
query GetUser($withEmail: Boolean!) {
  user(id: "1") {
    name
    email @include(if: $withEmail)
  }
}
```

---

## How GraphQL Travels over HTTP

GraphQL is normally sent as an HTTP `POST` with a JSON body.

### Request

```http
POST /graphql HTTP/1.1
Host: api.example.com
Content-Type: application/json
Authorization: Bearer <token>

{
  "query": "query GetUser($id: ID!) { user(id: $id) { name email } }",
  "variables": { "id": "123" },
  "operationName": "GetUser"
}
```

### Response

```http
HTTP/1.1 200 OK
Content-Type: application/json

{
  "data": {
    "user": { "name": "Harsh", "email": "harsh@example.com" }
  }
}
```

### Error Handling

A GraphQL response has two top-level keys: `data` and `errors`. A request that fails inside a resolver commonly still returns **`200 OK`**, with the failure described in `errors`.

```json
{
  "data": { "user": null },
  "errors": [
    {
      "message": "User not found",
      "path": ["user"],
      "extensions": { "code": "NOT_FOUND" }
    }
  ]
}
```

**Key points:**
- **Partial success is possible**: some fields return data, others return errors
- The client must check the `errors` array, not just the status code
- Non-200 codes are still used for transport-level problems (malformed JSON, `401` with no valid token, `500` when the server crashes)
- Monitoring that only watches HTTP status codes will miss GraphQL errors

---

## Resolvers and the N+1 Problem

### Resolvers

A **resolver** is the function that returns the value of one field. The server walks the query tree and calls a resolver for each field.

```javascript
const resolvers = {
  Query: {
    user: (parent, args, context) => context.db.users.findById(args.id),
  },
  User: {
    posts: (parent, args, context) =>
      context.db.posts.findByAuthorId(parent.id),
  },
};
```

Each resolver receives four arguments:

| Argument | Contains |
|----------|----------|
| `parent` | The result of the parent field's resolver |
| `args` | The arguments passed to this field |
| `context` | Per-request shared data (logged-in user, DB connection, loaders) |
| `info` | Details about the query and schema |

### The N+1 Problem

```graphql
query {
  posts {        # 1 query: fetch 100 posts
    title
    author {     # 100 queries: one per post
      name
    }
  }
}
```

The `author` resolver runs once per post, giving **1 + N** database queries.

### The Fix: Batching with DataLoader

DataLoader collects all the IDs requested during one tick of execution and fetches them in a single call.

```javascript
const userLoader = new DataLoader(async (ids) => {
  const users = await db.users.findByIds(ids); // WHERE id IN (...)
  return ids.map((id) => users.find((u) => u.id === id));
});

const resolvers = {
  Post: {
    author: (post, args, context) => context.userLoader.load(post.authorId),
  },
};
```

Result: **2 queries** instead of 101. Create a new loader per request so its cache is not shared between users.

---

## REST vs GraphQL

### Side-by-Side Example

**Goal:** show a user's name with the titles of their posts.

REST:

```
GET /api/users/123          → full user object
GET /api/users/123/posts    → full post objects
```

GraphQL:

```graphql
query {
  user(id: "123") {
    name
    posts {
      title
    }
  }
}
```

### Comparison Table

| Aspect | REST | GraphQL |
|--------|------|---------|
| **What it is** | Architectural style | Query language + runtime, with a formal spec |
| **Endpoints** | Many, one per resource (`/users`, `/posts`) | One (`/graphql`) |
| **HTTP methods** | `GET`, `POST`, `PUT`, `PATCH`, `DELETE` | Mostly `POST` |
| **Who shapes the response** | Server | Client |
| **Over-fetching / under-fetching** | Common | Avoided by design |
| **Round trips for related data** | Often several | Usually one |
| **Schema / typing** | Optional (OpenAPI/Swagger) | Mandatory, built in |
| **Versioning** | `/v1`, `/v2` | Usually none: add fields, mark old ones `@deprecated` |
| **Errors** | HTTP status codes | `errors` array, often with `200 OK` |
| **Caching** | Easy: HTTP caching by URL, CDN, `ETag` | Harder: one URL, `POST`; needs client cache or persisted queries |
| **Real-time** | Not built in (polling, SSE, WebSocket added separately) | Subscriptions are part of the spec |
| **File upload** | Simple (`multipart/form-data`) | Not in the spec; needs an extension or a separate REST endpoint |
| **Rate limiting** | Simple: count requests per endpoint | Harder: needs query cost / complexity analysis |
| **Documentation** | Written separately (Swagger) | Generated from the schema via introspection |
| **Learning curve** | Low | Higher |
| **Server complexity** | Lower | Higher (resolvers, batching, depth limits) |

### Advantages of GraphQL

- The client gets exactly the fields it needs, which saves bandwidth on mobile
- One request can fetch several related resources
- Strong typing catches invalid queries before they run
- Frontend can change its data needs without waiting for a new backend endpoint
- The API evolves without version numbers
- Good tooling: GraphiQL, Apollo, code generation for TypeScript types

### Disadvantages of GraphQL

- HTTP caching does not work out of the box
- The N+1 problem appears unless you batch
- A client can send a very deep or expensive query, so you need **depth limiting**, **complexity limiting**, and **timeouts**
- Status codes say little, so monitoring and error handling take more work
- Authorization has to be checked per field or per resolver, not per endpoint
- Too much setup for a small, simple CRUD API

### Advantages of REST

- Simple, widely understood, works with any HTTP tool (`curl`, browser, proxy)
- Caching is free through HTTP, CDNs, and browsers
- Status codes carry clear meaning
- Each endpoint is easy to secure, rate-limit, and monitor on its own
- Predictable performance per endpoint

### Disadvantages of REST

- Over-fetching and under-fetching
- Many round trips for screens that need nested data
- Endpoints multiply as clients ask for different shapes (`/users/123/summary`, `/users/123/full`)
- Versioning has to be managed
- No built-in type contract

---

## When to Use Which

### Choose REST when

- The API is simple, resource-based CRUD
- HTTP caching and CDNs matter (public, read-heavy data)
- It is a public API for third parties who expect a conventional interface
- File upload and download are a large part of the work
- The team is small and wants the least moving parts

### Choose GraphQL when

- Many clients (web, iOS, Android) need different shapes of the same data
- Screens need deeply nested or related data
- The frontend changes often and should not be blocked on backend changes
- You are aggregating several services behind one API (API gateway / BFF)
- Bandwidth is limited, such as on mobile networks

### Using both

They are not exclusive. Common setups:

- **GraphQL in front of REST**: GraphQL resolvers call existing REST microservices
- **GraphQL for app data, REST for the rest**: file uploads, webhooks, health checks, and auth callbacks stay REST

---

## Quick Reference

### REST to GraphQL mapping

| REST | GraphQL |
|------|---------|
| `GET /users` | `query { users { ... } }` |
| `GET /users/123` | `query { user(id: "123") { ... } }` |
| `POST /users` | `mutation { createUser(input: {...}) { ... } }` |
| `PUT` / `PATCH /users/123` | `mutation { updateUser(id: "123", input: {...}) { ... } }` |
| `DELETE /users/123` | `mutation { deleteUser(id: "123") }` |
| Polling / WebSocket | `subscription { ... }` |
| Route handler / controller | Resolver |
| OpenAPI / Swagger spec | Schema (SDL) |

### Key terms

| Term | Meaning |
|------|---------|
| **Schema** | The typed contract of the API |
| **SDL** | Schema Definition Language |
| **Query** | Read operation |
| **Mutation** | Write operation |
| **Subscription** | Real-time stream of events |
| **Resolver** | Function that returns a field's value |
| **Fragment** | Reusable set of fields |
| **Introspection** | Querying the schema itself |
| **DataLoader** | Batching and caching utility that fixes N+1 |
| **Persisted query** | Query stored on the server and called by ID or hash, which enables `GET` and caching |

### Common interview questions

1. **Is GraphQL a replacement for REST?** No. It is an alternative with different trade-offs, and the two are often used together.
2. **Does GraphQL only work over POST?** No. `GET` works for queries too, but `POST` is the usual choice because queries can be long.
3. **Why does GraphQL return 200 for errors?** The HTTP request itself succeeded; field-level failures are reported in the `errors` array, and partial data can still be returned.
4. **How do you cache GraphQL?** Client-side normalized cache (Apollo, Relay), persisted queries over `GET` with a CDN, and server-side caching inside resolvers or DataLoader.
5. **How do you protect a GraphQL API from expensive queries?** Depth limits, query complexity scoring, pagination limits, timeouts, and persisted queries (allow-list).
6. **What is the N+1 problem?** One query for a list plus one query per item for a nested field. Fixed by batching with DataLoader.

---

## Summary

- **GraphQL** is a typed query language where the client asks for exactly the fields it needs from a single endpoint.
- It has three operations: **Query** (read), **Mutation** (write), **Subscription** (real-time).
- The **schema** is the contract; **resolvers** supply the data for each field.
- Compared with **REST**, it removes over-fetching and under-fetching and cuts round trips, but makes caching, rate limiting, and error monitoring harder.
- **REST** fits simple, cacheable, public, resource-based APIs. **GraphQL** fits many clients with varied and nested data needs.
- Many real systems use both.
