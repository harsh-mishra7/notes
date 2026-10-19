# Service Mesh

## Brief

**A service mesh is an infrastructure layer that handles service-to-service communication — routing, retries, encryption, and telemetry — using proxies that sit next to every service, so application code doesn't have to.**

In a microservices system, every service needs the same networking features: find other services, load-balance, time out, retry, encrypt traffic, check who is calling, and record metrics. Without a mesh, every team re-implements these in libraries for every language. A mesh moves them **out of the app and into a proxy**, configured centrally.

The proxies form the **data plane** (they carry the actual traffic). A **control plane** tells all the proxies what to do. Istio, Linkerd, and Consul are the well-known meshes; Envoy is the most common proxy underneath.

---

## The problem: the same plumbing in every service

You have 40 services written in Java, Go, Python, and Node. Security wants all internal traffic encrypted and authenticated. SRE wants latency metrics for every call. The platform team wants to roll out new versions to 5% of traffic first.

```
WITHOUT a mesh: every service carries its own networking library

┌────────────────────┐   ┌────────────────────┐   ┌────────────────────┐
│ Orders (Java)      │   │ Users (Go)         │   │ Search (Python)    │
│ business logic     │   │ business logic     │   │ business logic     │
│ + retries lib v2.1 │   │ + retries lib v1.4 │   │ + different lib    │
│ + TLS certs        │   │ + TLS certs        │   │ + no TLS yet ❌    │
│ + metrics lib      │   │ + metrics lib      │   │ + custom metrics   │
│ + circuit breaker  │   │ + circuit breaker  │   │ + none ❌          │
└────────────────────┘   └────────────────────┘   └────────────────────┘
```

Changing a retry policy means changing code in 40 repos and redeploying them. Different languages behave differently. Some teams never get around to it.

---

## The analogy that makes it click

**A service mesh is giving every office worker a personal assistant who handles all their phone calls.**

- The worker (your service) just says "Get me Users on the line." The assistant (sidecar proxy) looks up the number, dials, retries if busy, uses an encrypted line, checks the caller's ID badge, and logs how long every call took.
- The office manager (control plane) gives all assistants the same rulebook: "Calls to Payments time out after 2 s," "Send 5% of calls to the new Search team."
- Change the rulebook once, and every assistant follows it — no worker has to learn anything new.

---

## The vocabulary

| Term | Meaning |
|---|---|
| **Sidecar proxy** | A proxy container running next to each service instance (same pod), intercepting all its traffic. |
| **Data plane** | All the proxies together — they move the real requests. |
| **Control plane** | The central brain that configures proxies, distributes certificates and service endpoints. |
| **mTLS** | Mutual TLS — *both* sides present certificates, so traffic is encrypted and both identities are verified. |
| **East-west traffic** | Service-to-service traffic inside the cluster (the mesh's job). |
| **North-south traffic** | Traffic entering/leaving the cluster (the [API gateway](../../basics/06-building-blocks/02-reverse-proxy-and-api-gateway.md)'s job). |
| **Ambient / sidecarless** | Mesh designs that drop the per-pod sidecar in favour of shared per-node proxies. |

---

## How the sidecar pattern works

```
          Pod: Orders                                Pod: Users
  ┌──────────────────────────────┐          ┌──────────────────────────────┐
  │  ┌─────────┐   ┌──────────┐  │   mTLS   │  ┌──────────┐   ┌─────────┐  │
  │  │ Orders  │──►│ Sidecar  │──┼─────────►┼─►│ Sidecar  │──►│ Users   │  │
  │  │  app    │   │ (Envoy)  │  │encrypted │  │ (Envoy)  │   │  app    │  │
  │  └─────────┘   └──────────┘  │          │  └──────────┘   └─────────┘  │
  │  calls http://users          │          │  app sees plain HTTP from    │
  │  (plain HTTP, localhost)     │          │  localhost                   │
  └──────────────────────────────┘          └──────────────────────────────┘
                    ▲                                     ▲
                    └──────────── config, certs, ─────────┘
                                  endpoints
                          ┌───────────────────┐
                          │   Control plane   │
                          │ (e.g. istiod)     │
                          └───────────────────┘
```

Step by step for one request:

1. Orders calls `http://users/profile/42` as if nothing special exists.
2. Network rules (iptables, set up when the pod starts) redirect the outbound connection to the local sidecar.
3. Orders' sidecar picks a healthy Users instance (from the control plane's endpoint list), applies timeouts/retries, and opens an **mTLS** connection.
4. Users' sidecar terminates mTLS, checks the caller's identity against policy ("Is Orders allowed to call Users?"), and forwards to the Users app on localhost.
5. Both sidecars emit metrics, logs, and trace spans for the call.

The app code didn't change at all.

---

## Data plane vs control plane

| | **Data plane** | **Control plane** |
|---|---|---|
| What it is | The proxies (Envoy, linkerd2-proxy) | Central management service (istiod, Linkerd's control plane) |
| Touches every request? | ✅ Yes | ❌ No |
| Job | Route, balance, retry, encrypt, enforce policy, record telemetry | Push config, service endpoints, and certificates to proxies |
| If it goes down | Traffic for those pods breaks | Proxies keep running on their last known config; you just can't change anything |

That last row is an important design property: the control plane is **not** on the request path, so a control plane outage doesn't immediately stop traffic.

---

## What you get "for free"

### 1. mTLS and zero-trust security

The control plane acts as a certificate authority. It issues each workload a short-lived certificate tied to its identity (in Istio, a SPIFFE ID based on the Kubernetes service account) and rotates it automatically.

```
Orders sidecar ──── "I am spiffe://cluster/ns/shop/sa/orders" ────► Users sidecar
               ◄─── "I am spiffe://cluster/ns/shop/sa/users"  ─────
               Both verified ✅  Policy: orders → users allowed ✅
```

You get encryption **and** identity-based authorization ("only Orders may call Payments") without any app changing a line. See [Authentication & Authorization](../../basics/02-client-server-and-apis/04-authentication-and-authorization.md).

### 2. Traffic shifting and canaries

Because every call goes through a proxy, routing is just config:

```
                     ┌── 95% ──► Search v1
Clients ──► proxies ─┤
                     └──  5% ──► Search v2 (canary)
   watch error rate & latency ──► healthy? shift to 25% → 50% → 100%
                                  broken?  shift back to 0% instantly
```

You can also route by header (`x-beta-user: true` → v2), mirror traffic to a new version (copy requests, ignore its responses), or inject faults (delays, errors) for [chaos testing](../06-reliability-and-observability/04-chaos-engineering.md).

### 3. Resilience

Timeouts, retries with budgets, connection limits, and per-host outlier ejection — the patterns from [Circuit Breaker & Bulkhead](./03-circuit-breaker-and-bulkhead.md) — configured per service, consistent across languages.

### 4. Observability

Every proxy reports the "golden signals" for every call: request rate, error rate, latency percentiles. You get a service dependency graph without instrumenting code. The proxies can also emit trace spans, **but** the app must still forward trace headers (like `traceparent`) from incoming to outgoing requests, or the spans won't link into one trace. See [Logs, Metrics & Traces](../06-reliability-and-observability/02-logs-metrics-traces.md).

---

## The main players

| Mesh / proxy | Notes |
|---|---|
| **Envoy** | A high-performance L4/L7 proxy written in C++, originally from Lyft. Not a mesh by itself — it's the data plane that Istio, Consul, AWS App Mesh, and others build on. Configured dynamically via its xDS APIs. |
| **Istio** | The most feature-rich mesh. Control plane `istiod`; Envoy sidecars or ambient mode. Powerful but has a reputation for complexity. CNCF graduated. |
| **Linkerd** | Focus on simplicity and low overhead. Uses its own lightweight Rust proxy (`linkerd2-proxy`) rather than Envoy. CNCF graduated. |
| **Consul service mesh** | HashiCorp's mesh built on Consul's service discovery, with Envoy as the proxy; works across Kubernetes and VMs. |
| **Cilium service mesh** | Uses eBPF in the Linux kernel for much of the networking, with a per-node Envoy for L7 features — no sidecars. |

---

## Sidecarless: ambient mode

Sidecars have real costs: one proxy per pod (hundreds of MB of RAM across a big cluster), extra latency from two proxy hops per call, and the app pod must be restarted to inject or upgrade the sidecar.

**Istio ambient mode** (generally available since Istio 1.24, late 2024) splits the work into two layers:

```
SIDECAR MODE                              AMBIENT MODE

Pod [app + proxy]  Pod [app + proxy]      Pod [app]   Pod [app]   Pod [app]
Pod [app + proxy]  Pod [app + proxy]          │           │           │
                                          ┌───▼───────────▼───────────▼───┐
one proxy per pod                         │ ztunnel (one per node)        │ L4: mTLS,
                                          │                               │ identity, L4 policy
                                          └───────────────┬───────────────┘
                                                          │ only if L7 needed
                                                  ┌───────▼────────┐
                                                  │ waypoint proxy │ L7: HTTP routing,
                                                  │ (per namespace │ retries, canaries
                                                  │  or service)   │
                                                  └────────────────┘
```

- **ztunnel** (a per-node Rust proxy) gives every pod mTLS and basic telemetry.
- **Waypoint proxies** (Envoy) are deployed only for services that need L7 features.
- Apps don't restart to join the mesh, and you pay for L7 only where you use it.

---

## The costs

| Cost | Detail |
|---|---|
| **Latency** | Two extra proxy hops per call (sidecar mode). Usually around a millisecond or less at p50, but it adds up in deep call chains. |
| **Resources** | CPU and memory for every proxy; can be a noticeable share of a cluster. |
| **Complexity** | New CRDs, new failure modes, a control plane to upgrade, iptables magic to debug. "Is it my app or the mesh?" |
| **Learning curve** | Teams must understand mesh config to debug routing and mTLS issues. |
| **Upgrades** | Upgrading the mesh touches every workload in the cluster. |

---

## Do you need one?

| Probably yes | Probably not |
|---|---|
| Many services, many languages | A handful of services in one language |
| Compliance requires mTLS everywhere | Network-level encryption already covers you |
| You do frequent canaries and traffic splitting | Simple rolling deploys are enough |
| Platform team exists to own it | No one has time to operate it |

A common path: start with a library or a simple ingress, adopt a mesh when the number of services and the security requirements justify it — and consider Linkerd or ambient mode if overhead is the main worry.

---

## Gotchas

- **The app must still propagate trace headers** — the mesh can't link spans across your code for you.
- **Retries in the app *and* in the mesh multiply.** Pick one layer.
- **Startup ordering:** if the app starts before its sidecar is ready, its first calls fail. Istio has an option to hold the app until the proxy is ready; Kubernetes native sidecar containers also help.
- **Jobs and CronJobs** with sidecars may never finish because the proxy keeps running (native sidecars fix this).
- **A mesh is not an API gateway.** It handles internal east-west traffic; you still need an edge for auth, rate limiting, and public routing (see [API Gateway](../../basics/06-building-blocks/02-reverse-proxy-and-api-gateway.md)).
