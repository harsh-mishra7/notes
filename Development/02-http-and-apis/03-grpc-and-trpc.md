# gRPC and tRPC

## Table of Contents
1. [What is gRPC?](#what-is-grpc)
2. [RPC vs REST Thinking](#rpc-vs-rest-thinking)
3. [Protocol Buffers](#protocol-buffers)
4. [How gRPC Works](#how-grpc-works)
5. [The Four Types of RPC](#the-four-types-of-rpc)
6. [gRPC and HTTP/2](#grpc-and-http2)
7. [Status Codes and Error Handling](#status-codes-and-error-handling)
8. [Metadata, Deadlines, and Interceptors](#metadata-deadlines-and-interceptors)
9. [gRPC in the Browser](#grpc-in-the-browser)
10. [gRPC vs REST vs GraphQL](#grpc-vs-rest-vs-graphql)
11. [When to Use gRPC](#when-to-use-grpc)
12. [tRPC](#trpc)
13. [Quick Reference](#quick-reference)

---

## What is gRPC?

gRPC is a **high-performance, open-source RPC (Remote Procedure Call) framework**. Google built it from its internal system called Stubby and open-sourced it in 2015. It is now a CNCF project.

The main idea: **calling a function on another machine should look like calling a local function.**

```javascript
// Looks like a local call, but runs on another server
const user = await userClient.getUser({ id: "123" });
```

**Characteristics:**
- **Contract-first**: The API is defined in a `.proto` file before any code is written
- **Binary format**: Uses Protocol Buffers (protobuf), not JSON
- **HTTP/2 transport**: Multiplexing, header compression, streaming
- **Code generation**: Client and server code is generated from the `.proto` file
- **Language-neutral**: Go, Java, Python, C++, Node.js, C#, Rust, and more can talk to each other
- **Streaming built in**: Client, server, and bidirectional streaming

---

## RPC vs REST Thinking

REST is built around **resources** (nouns). RPC is built around **actions** (verbs).

| REST | gRPC |
|------|------|
| `GET /users/123` | `GetUser(GetUserRequest)` |
| `POST /users` | `CreateUser(CreateUserRequest)` |
| `POST /orders/55/cancel` | `CancelOrder(CancelOrderRequest)` |

In REST you ask "which resource and which HTTP method?" In gRPC you ask "which method on which service?"

---

## Protocol Buffers

Protocol Buffers (protobuf) is the **Interface Definition Language (IDL)** and the **serialization format** that gRPC uses by default.

### A `.proto` File

```protobuf
syntax = "proto3";

package user.v1;

service UserService {
  rpc GetUser (GetUserRequest) returns (User);
  rpc CreateUser (CreateUserRequest) returns (User);
}

message GetUserRequest {
  string id = 1;
}

message CreateUserRequest {
  string name = 1;
  string email = 2;
}

message User {
  string id = 1;
  string name = 2;
  string email = 3;
  repeated string roles = 4;
  Role role = 5;
}

enum Role {
  ROLE_UNSPECIFIED = 0;
  ROLE_ADMIN = 1;
  ROLE_USER = 2;
}
```

### Parts of the File

| Keyword | Purpose |
|---------|---------|
| `syntax` | Protobuf version (`proto3` is the current one) |
| `package` | Namespace, also used for versioning (`user.v1`) |
| `service` | A group of RPC methods |
| `rpc` | One method: request type and response type |
| `message` | A structured data type |
| `enum` | Fixed set of values; the first value must be `0` |
| `repeated` | A list |

### Field Numbers

The number after each field (`= 1`, `= 2`) is the **field tag**. The binary message stores the tag, **not the field name**. That is why protobuf is small.

**Rules:**
- Never change the number of an existing field
- Never reuse a number from a deleted field; mark it `reserved`
- Numbers 1 to 15 use one byte, so give them to the most common fields

```protobuf
message User {
  reserved 3;
  reserved "email";
  string id = 1;
  string name = 2;
}
```

### Common Scalar Types

| Protobuf | Meaning |
|----------|---------|
| `string` | UTF-8 text |
| `bytes` | Raw bytes |
| `bool` | Boolean |
| `int32`, `int64` | Signed integers |
| `uint32`, `uint64` | Unsigned integers |
| `float`, `double` | Floating point |

### Protobuf vs JSON

JSON:

```json
{ "id": "123", "name": "Harsh", "email": "harsh@example.com" }
```

Protobuf sends roughly the tags and values only, in binary. The receiver uses the `.proto` definition to know that tag `2` means `name`.

| Aspect | JSON | Protobuf |
|--------|------|----------|
| **Format** | Text | Binary |
| **Size** | Larger (field names repeated) | Smaller (field numbers) |
| **Speed** | Slower to parse | Faster to parse |
| **Human-readable** | Yes | No |
| **Schema** | Optional | Required |
| **Types** | Loose | Strict |

### Backward and Forward Compatibility

- **Adding a field** is safe: old clients ignore unknown fields
- **Removing a field** is safe if you `reserve` its number
- **Missing fields** take a default value (`0`, `""`, `false`, empty list)
- **Changing a field's type or number** breaks compatibility

---

## How gRPC Works

### The Flow

```
1. Write the .proto file
2. Run the protoc compiler
3. Get generated code:
     - Client side: a "stub"
     - Server side: a base class / interface to implement
4. Server implements the methods
5. Client calls methods on the stub
```

```
Client                                          Server
------                                          ------
App code                                        Service implementation
   ↓ call stub.GetUser(req)                        ↑
Stub (generated)                                Server skeleton (generated)
   ↓ serialize to protobuf                         ↑ deserialize
HTTP/2 channel  ─────── binary frames ──────→  HTTP/2 listener
```

### Key Terms

| Term | Meaning |
|------|---------|
| **Stub** | Generated client object whose methods match the service |
| **Channel** | A long-lived connection to a server address, reused for many calls |
| **Service** | The set of methods defined in the `.proto` file |
| **protoc** | The compiler that generates code from `.proto` files |

### Server Example (Node.js)

```javascript
const grpc = require("@grpc/grpc-js");
const protoLoader = require("@grpc/proto-loader");

const def = protoLoader.loadSync("user.proto");
const proto = grpc.loadPackageDefinition(def).user.v1;

const server = new grpc.Server();

server.addService(proto.UserService.service, {
  GetUser: (call, callback) => {
    const user = { id: call.request.id, name: "Harsh", email: "harsh@example.com" };
    callback(null, user);
  },
});

server.bindAsync("0.0.0.0:50051", grpc.ServerCredentials.createInsecure(), () => {
  console.log("gRPC server on port 50051");
});
```

### Client Example (Node.js)

```javascript
const client = new proto.UserService(
  "localhost:50051",
  grpc.credentials.createInsecure()
);

client.GetUser({ id: "123" }, (err, user) => {
  if (err) return console.error(err.code, err.message);
  console.log(user);
});
```

---

## The Four Types of RPC

The `stream` keyword in the `.proto` file decides the type.

```protobuf
service ChatService {
  rpc GetMessage (Request) returns (Response);                   // Unary
  rpc ListMessages (Request) returns (stream Response);          // Server streaming
  rpc UploadMessages (stream Request) returns (Response);        // Client streaming
  rpc Chat (stream Request) returns (stream Response);           // Bidirectional
}
```

### 1. Unary

One request, one response. The same as a normal REST call.

```
Client ── request ──→ Server
Client ←─ response ── Server
```

**Use case:** fetch a user, create an order.

### 2. Server Streaming

One request, many responses.

```
Client ── request ──→ Server
Client ←─ response 1 ─ Server
Client ←─ response 2 ─ Server
Client ←─ response N ─ Server
```

**Use case:** live stock prices, large result sets, progress updates.

### 3. Client Streaming

Many requests, one response.

```
Client ── request 1 ──→ Server
Client ── request 2 ──→ Server
Client ── request N ──→ Server
Client ←─ response ──── Server
```

**Use case:** file upload in chunks, sending sensor or log data in bulk.

### 4. Bidirectional Streaming

Both sides send many messages independently over the same connection.

```
Client ⇄ Server   (both send at any time)
```

**Use case:** chat, multiplayer games, live collaboration.

---

## gRPC and HTTP/2

gRPC needs HTTP/2. These HTTP/2 features are what make it fast.

| HTTP/2 Feature | What it gives gRPC |
|----------------|--------------------|
| **Multiplexing** | Many calls share one TCP connection at the same time |
| **Binary framing** | Efficient to parse, pairs well with protobuf |
| **Header compression (HPACK)** | Repeated headers cost almost nothing |
| **Streams** | The base for all four RPC types |
| **Flow control** | A fast sender cannot overwhelm a slow receiver |

### What a gRPC Call Looks Like on the Wire

```
HEADERS frame
  :method = POST
  :path = /user.v1.UserService/GetUser
  content-type = application/grpc
  grpc-timeout = 1S

DATA frame
  <1 byte compressed flag><4 byte length><protobuf message>

HEADERS frame (trailers)
  grpc-status = 0
  grpc-message = OK
```

**Key points:**
- Every gRPC call is an HTTP/2 `POST`
- The path is `/<package>.<Service>/<Method>`
- The gRPC status is sent in **trailers**, after the body
- The HTTP status is almost always `200`; the real result is in `grpc-status`

---

## Status Codes and Error Handling

gRPC has its own status codes. It does not use HTTP status codes for application results.

| Code | Name | Meaning | Closest HTTP |
|------|------|---------|--------------|
| 0 | `OK` | Success | 200 |
| 1 | `CANCELLED` | Caller cancelled the call | 499 |
| 2 | `UNKNOWN` | Unknown error | 500 |
| 3 | `INVALID_ARGUMENT` | Bad input from the client | 400 |
| 4 | `DEADLINE_EXCEEDED` | Call took too long | 504 |
| 5 | `NOT_FOUND` | Resource does not exist | 404 |
| 6 | `ALREADY_EXISTS` | Resource already exists | 409 |
| 7 | `PERMISSION_DENIED` | Caller is known but not allowed | 403 |
| 8 | `RESOURCE_EXHAUSTED` | Quota or rate limit hit | 429 |
| 9 | `FAILED_PRECONDITION` | System not in the required state | 400 |
| 10 | `ABORTED` | Conflict, such as a failed transaction | 409 |
| 12 | `UNIMPLEMENTED` | Method not supported | 501 |
| 13 | `INTERNAL` | Server bug | 500 |
| 14 | `UNAVAILABLE` | Service is down; safe to retry | 503 |
| 16 | `UNAUTHENTICATED` | Missing or invalid credentials | 401 |

### Returning an Error

```javascript
GetUser: (call, callback) => {
  const user = db.find(call.request.id);
  if (!user) {
    return callback({
      code: grpc.status.NOT_FOUND,
      message: "User not found",
    });
  }
  callback(null, user);
},
```

---

## Metadata, Deadlines, and Interceptors

### Metadata

Key-value pairs sent with a call. They are the gRPC version of HTTP headers, used for auth tokens, request IDs, and tracing.

```javascript
const metadata = new grpc.Metadata();
metadata.add("authorization", "Bearer <token>");

client.GetUser({ id: "123" }, metadata, callback);
```

### Deadlines

A deadline is the point in time by which the client wants the call finished. If it passes, the call fails with `DEADLINE_EXCEEDED`.

```javascript
const deadline = new Date(Date.now() + 2000); // 2 seconds

client.GetUser({ id: "123" }, { deadline }, callback);
```

**Key points:**
- Always set a deadline; without one, a call can wait forever
- The deadline **propagates**: if service A calls B and B calls C, C knows how much time is left
- When the deadline passes, the server should stop working on the request

### Interceptors

Interceptors are the gRPC version of **middleware**. They run before and after each call.

**Common uses:**
- Authentication and authorization
- Logging and metrics
- Retries
- Tracing

### Security

- **TLS**: encrypts the channel; the standard for production
- **mTLS (mutual TLS)**: both client and server present certificates; common between microservices
- **Token-based**: JWT or OAuth token sent in metadata

### Load Balancing

A gRPC channel keeps one long-lived HTTP/2 connection. A normal L4 (TCP) load balancer picks a backend **once per connection**, so all calls from that client go to the same server.

**Fixes:**
- **L7 load balancer / proxy** that understands HTTP/2 (Envoy, Nginx, Linkerd, Istio)
- **Client-side load balancing**: the client knows all backend addresses and spreads calls across them

---

## gRPC in the Browser

Browsers cannot use gRPC directly. JavaScript in the browser has no access to HTTP/2 frames or trailers.

**Options:**

| Option | How it works |
|--------|--------------|
| **gRPC-Web** | A browser-friendly variant; a proxy (usually Envoy) translates it to real gRPC |
| **gRPC-Gateway** | Generates a REST + JSON API from the `.proto` file and forwards to gRPC |
| **Connect** | A protocol and library that works over HTTP/1.1 and HTTP/2, and also speaks gRPC |
| **BFF layer** | Browser talks REST or GraphQL to a backend, which talks gRPC to the services |

gRPC-Web supports unary and server streaming. It does **not** support client streaming or bidirectional streaming.

The usual architecture:

```
Browser / Mobile ── REST or GraphQL ──→ API Gateway ── gRPC ──→ Microservices
```

---

## gRPC vs REST vs GraphQL

| Aspect | REST | GraphQL | gRPC |
|--------|------|---------|------|
| **Style** | Resource-based | Query language | Remote procedure call |
| **Transport** | HTTP/1.1 or HTTP/2 | HTTP/1.1 or HTTP/2 | HTTP/2 only |
| **Data format** | JSON (usually) | JSON | Protobuf (binary) |
| **Contract** | Optional (OpenAPI) | Schema (SDL) | `.proto` file, required |
| **Endpoints** | Many URLs | One URL | One path per method |
| **Code generation** | Optional | Optional | Built in |
| **Streaming** | No (needs SSE / WebSocket) | Subscriptions | Four modes, built in |
| **Browser support** | Full | Full | Needs gRPC-Web and a proxy |
| **Human-readable** | Yes | Yes | No |
| **Performance** | Good | Good | Best |
| **Payload size** | Larger | Depends on query | Smallest |
| **Caching** | Easy (HTTP cache, CDN) | Hard | Hard |
| **Debugging** | Easy (`curl`, browser) | Easy (GraphiQL) | Needs tools (`grpcurl`, Postman) |
| **Errors** | HTTP status codes | `errors` array | gRPC status codes |
| **Best for** | Public APIs, simple CRUD | Client-facing APIs with varied data needs | Internal service-to-service calls |

### Advantages of gRPC

- Small payloads and fast serialization
- One connection carries many calls at once
- Strict contract shared by all teams and languages
- Generated clients mean no hand-written HTTP code
- Streaming in both directions
- Deadlines and cancellation are part of the framework

### Disadvantages of gRPC

- No direct browser support
- Binary messages cannot be read without tools
- HTTP caching and CDNs do not apply
- Client and server must share the `.proto` file and regenerate code on changes
- Load balancing needs an L7 proxy or client-side balancing
- Higher learning curve and more tooling

---

## When to Use gRPC

### Choose gRPC when

- Microservices talk to each other inside your system
- Low latency and high throughput matter
- Services are written in different languages
- You need streaming (live feeds, chat, telemetry)
- Mobile clients need small payloads on slow networks
- You want a strict, enforced contract between teams

### Avoid gRPC when

- The API is called directly from a browser
- It is a public API for third-party developers
- Responses should be cached by a CDN
- The API is simple CRUD and human-readable debugging matters more than speed

### Who uses it

Google, Netflix, Uber, Square, and Dropbox use gRPC between services. Kubernetes and etcd expose gRPC APIs.

---

## tRPC

### What is tRPC?

tRPC stands for **TypeScript Remote Procedure Call**. It is a library for building **end-to-end type-safe APIs** when both the client and the server are written in TypeScript.

The main idea: **the client imports the server's types, so calling the API is a typed function call with no schema file and no code generation.**

> Despite the name, tRPC is **not related to gRPC**. It does not use Protocol Buffers or need HTTP/2. They only share the RPC idea: call a remote function as if it were local.

**Characteristics:**
- **TypeScript only**: client and server must both be TypeScript
- **No schema file**: the router code is the contract
- **No code generation**: types are inferred by the TypeScript compiler
- **Plain HTTP + JSON**: works over HTTP/1.1, in any browser
- **Runtime validation**: inputs are checked with a validator, usually Zod
- **Small**: a thin layer, often used with Next.js and React Query

### Core Concepts

| Term | Meaning |
|------|---------|
| **Procedure** | One API function: a `query`, `mutation`, or `subscription` |
| **Router** | A group of procedures; routers can be nested |
| **Input validator** | Schema (Zod) that checks the input at runtime and gives it a type |
| **Context** | Per-request data shared by all procedures (logged-in user, DB) |
| **Middleware** | Code that runs before a procedure (auth, logging) |
| **Link** | Client-side piece that controls how requests are sent (batching, etc.) |

| Procedure type | Purpose | HTTP method |
|----------------|---------|-------------|
| `query` | Read data | `GET` |
| `mutation` | Change data | `POST` |
| `subscription` | Real-time stream | SSE or WebSocket |

### Server Example

```typescript
import { initTRPC, TRPCError } from "@trpc/server";
import { z } from "zod";

const t = initTRPC.create();

export const appRouter = t.router({
  getUser: t.procedure
    .input(z.object({ id: z.string() }))
    .query(async ({ input }) => {
      const user = await db.users.findById(input.id);
      if (!user) {
        throw new TRPCError({ code: "NOT_FOUND", message: "User not found" });
      }
      return user;
    }),

  createUser: t.procedure
    .input(z.object({ name: z.string(), email: z.string().email() }))
    .mutation(async ({ input }) => {
      return db.users.create(input);
    }),
});

// Only the TYPE is exported to the client, not the code
export type AppRouter = typeof appRouter;
```

### Client Example

```typescript
import { createTRPCClient, httpBatchLink } from "@trpc/client";
import type { AppRouter } from "../server/router";

const trpc = createTRPCClient<AppRouter>({
  links: [httpBatchLink({ url: "http://localhost:3000/trpc" })],
});

const user = await trpc.getUser.query({ id: "123" });
//    ^ fully typed: the editor knows user.name, user.email

await trpc.createUser.mutate({ name: "Harsh", email: "harsh@example.com" });
```

**What you get:**
- Autocomplete for every procedure name, input, and output
- If the server renames a field, the client fails to **compile**, not at runtime
- `import type` is removed at build time, so no server code reaches the browser

### What It Looks Like on the Wire

tRPC is ordinary HTTP with JSON. The procedure name is the path.

```http
GET /trpc/getUser?input={"id":"123"} HTTP/1.1
```

```json
{
  "result": {
    "data": { "id": "123", "name": "Harsh", "email": "harsh@example.com" }
  }
}
```

(The `input` value is URL-encoded in a real request.)

**Key points:**
- **Batching**: `httpBatchLink` combines several calls made at the same time into one HTTP request
- **Errors**: tRPC has its own error codes (`BAD_REQUEST`, `UNAUTHORIZED`, `NOT_FOUND`, `INTERNAL_SERVER_ERROR`, ...) and maps them to matching HTTP status codes
- **Not REST**: URLs are procedure names, not resources, so the API is awkward for outside consumers

### Middleware and Protected Procedures

```typescript
const isAuthed = t.middleware(({ ctx, next }) => {
  if (!ctx.user) throw new TRPCError({ code: "UNAUTHORIZED" });
  return next({ ctx: { user: ctx.user } });
});

const protectedProcedure = t.procedure.use(isAuthed);
```

### gRPC vs tRPC

| Aspect | gRPC | tRPC |
|--------|------|------|
| **Full name** | gRPC Remote Procedure Call | TypeScript Remote Procedure Call |
| **Languages** | Many (Go, Java, Python, C++, ...) | TypeScript only |
| **Contract** | `.proto` file | The server's TypeScript types |
| **Code generation** | Required (`protoc`) | None |
| **Data format** | Protobuf (binary) | JSON (text) |
| **Transport** | HTTP/2 only | HTTP/1.1 or HTTP/2 |
| **Browser support** | Needs gRPC-Web and a proxy | Works directly |
| **Streaming** | Four modes, including bidirectional | Subscriptions (server to client) |
| **Type safety** | At compile time, from generated code | At compile time, from inferred types |
| **Runtime validation** | By protobuf decoding | By Zod (or another validator) |
| **Performance** | Highest | Same as a JSON REST API |
| **Coupling** | Loose: share a `.proto` file | Tight: client needs the server's types |
| **Typical use** | Service-to-service, polyglot backends | Full-stack TypeScript app, frontend to its own backend |

### Advantages of tRPC

- End-to-end type safety with almost no setup
- No schema to write and no build step to generate code
- Very fast development: change the server, the client updates at once
- Works in every browser with plain HTTP
- Good integration with React Query and Next.js

### Disadvantages of tRPC

- TypeScript on both sides only; a Go, Java, or Swift client gets no benefit
- Client and server are tightly coupled, so it works best in a monorepo
- Not suited to public APIs for third parties
- No binary format, so no performance gain over REST
- Large routers can slow down the TypeScript compiler and editor

### When to Use tRPC

**Choose tRPC when:**
- One team owns both frontend and backend, both in TypeScript
- The code lives in a monorepo or a full-stack framework (Next.js, T3 stack)
- The API is internal to the app, not public

**Avoid tRPC when:**
- Clients are written in other languages (native mobile, other backends)
- You are building a public API
- Frontend and backend are owned by separate teams with separate release cycles

---

## Quick Reference

### REST to gRPC mapping

| REST | gRPC |
|------|------|
| URL + HTTP method | Service + method name |
| JSON body | Protobuf message |
| HTTP headers | Metadata |
| HTTP status code | gRPC status code |
| OpenAPI / Swagger | `.proto` file |
| Middleware | Interceptor |
| Timeout | Deadline |
| SSE / WebSocket | Streaming RPC |

### Key terms

| Term | Meaning |
|------|---------|
| **RPC** | Remote Procedure Call |
| **Protobuf** | Protocol Buffers: the IDL and binary format |
| **IDL** | Interface Definition Language |
| **protoc** | Compiler that generates code from `.proto` files |
| **Stub** | Generated client |
| **Channel** | Reusable connection to a server |
| **Unary** | One request, one response |
| **Metadata** | Key-value pairs sent with a call |
| **Deadline** | Time by which a call must finish |
| **Interceptor** | Middleware for gRPC calls |
| **Trailers** | Headers sent after the body; carry the gRPC status |
| **mTLS** | Mutual TLS: both sides verify each other |

### Common interview questions

1. **Why is gRPC faster than REST?** Binary protobuf is smaller and quicker to parse than JSON, and HTTP/2 multiplexes many calls over one connection with compressed headers.
2. **Why does gRPC need HTTP/2?** It depends on HTTP/2 streams for multiplexing and streaming, and on trailers to send the status after the body.
3. **Why can a browser not call gRPC directly?** Browser APIs do not expose HTTP/2 frames or trailers. gRPC-Web with a proxy solves this.
4. **What happens if you change a field number in a `.proto` file?** Old and new code will read the wrong field. Field numbers must never change or be reused.
5. **Why is load balancing harder with gRPC?** Connections are long-lived, so a TCP load balancer sends all calls on one connection to the same backend. Use an L7 proxy or client-side balancing.
6. **What is the difference between a timeout and a deadline?** A timeout is a duration for one hop. A deadline is an absolute point in time that is passed down the whole call chain.
7. **What are the four types of gRPC calls?** Unary, server streaming, client streaming, and bidirectional streaming.
8. **Is tRPC a version of gRPC?** No. tRPC is a TypeScript library that sends JSON over normal HTTP and shares types between client and server. gRPC is a multi-language framework using protobuf over HTTP/2.
9. **How does tRPC give type safety without code generation?** The client imports the router's TypeScript type (`import type`), and the compiler infers every input and output from it.
10. **When would you pick tRPC over gRPC?** For a full-stack TypeScript app where the browser calls its own backend. Pick gRPC for calls between backend services, especially in different languages.

---

## Summary

- **gRPC** is an RPC framework where you define services in a `.proto` file and call remote methods like local functions.
- It uses **Protocol Buffers** for a compact binary format and **HTTP/2** for multiplexing and streaming.
- It supports four call types: **unary**, **server streaming**, **client streaming**, and **bidirectional streaming**.
- It has its own **status codes**, plus **metadata**, **deadlines**, and **interceptors**.
- It is the usual choice for **internal microservice communication**. REST and GraphQL remain better for browsers and public APIs.
- A common design uses REST or GraphQL at the edge and gRPC between services.
- **tRPC** is a separate, TypeScript-only library: JSON over plain HTTP, no schema file, no code generation, with types shared directly between client and server. It fits full-stack TypeScript apps, not polyglot or public APIs.
