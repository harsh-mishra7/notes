# Service Discovery

## Brief

**Service discovery is how one service finds the current network addresses of the healthy instances of another service, without anyone hard-coding IPs.**

In a microservices system, instances come and go all the time — autoscaling adds them, deploys replace them, crashes kill them. Their IPs change constantly. Service discovery keeps a live list of "who is running where" (the **service registry**) and gives callers a way to look it up.

There are two broad styles: the caller looks up the list and picks an instance itself (**client-side discovery**), or the caller talks to a fixed address and a load balancer/proxy does the lookup (**server-side discovery**). DNS and Kubernetes Services are the most common real-world forms.

---

## The problem: static IPs don't survive the cloud

The old way: put the addresses in a config file.

```yaml
# orders-service config
users_service_hosts:
  - 10.0.1.12:8080
  - 10.0.1.13:8080
```

This breaks constantly:

```
10:00   Users runs on 10.0.1.12 and 10.0.1.13           config ✅
10:05   Autoscaler adds 10.0.1.40 (traffic spike)        Orders never sends to it ❌
10:12   10.0.1.12 crashes, replaced by 10.0.1.57         Orders keeps calling a dead IP ❌
10:30   Deploy replaces ALL instances with new IPs       Orders is 100% broken ❌
```

In containers, a pod's IP is assigned when it starts and is gone when it stops. A service may have 3 instances at night and 300 at peak. Someone (or something) must track this in real time.

---

## The analogy that makes it click

**Service discovery is a restaurant's host stand with a live seating chart.**

- Waiters (service instances) **check in** at the start of their shift and **check out** when they leave. That's **registration**.
- The host glances around every few minutes: "Is Sam still on the floor?" If not, Sam is crossed off. That's a **health check**.
- When a party (a request) arrives, they don't need to know which waiters are working today — they ask the host, who points them to an available one. That's **lookup**.
- Either the guests read the chart themselves and pick a waiter (**client-side**), or the host walks them over (**server-side**).

---

## The vocabulary

| Term | Meaning |
|---|---|
| **Service registry** | A database of service names → list of live instance addresses. |
| **Registration** | An instance adding itself (or being added) to the registry. |
| **Deregistration** | Removing an instance when it stops or fails health checks. |
| **Health check** | A periodic probe (HTTP `/health`, TCP connect, heartbeat) to see if an instance is alive. |
| **Client-side discovery** | Caller queries the registry and load-balances itself. |
| **Server-side discovery** | Caller hits a router/LB; the router queries the registry. |
| **TTL / lease** | How long a registration stays valid without being renewed. |

---

## Registration: how instances get into the registry

| Style | How | Example |
|---|---|---|
| **Self-registration** | The service calls the registry on startup, sends heartbeats, deregisters on shutdown. | Netflix Eureka client |
| **Third-party registration** | A separate component (the platform) watches instances and updates the registry. Services don't know the registry exists. | Kubernetes (the control plane tracks pods), Consul agents / Registrator, AWS ECS → Cloud Map |

Third-party registration is more common today because the platform already knows when a container starts or dies, and app code stays simpler.

---

## Client-side discovery

The caller asks the registry for the list and picks an instance itself.

```
                 ┌───────────────────┐
                 │ Service Registry  │
                 │ users: [A, B, C]  │
                 └────────▲──────────┘
       1. "where is       │      ▲  register + heartbeat
          users?"         │      │
                          │   ┌──┴──────────────────┐
  ┌────────────────┐      │   │ Users A  10.0.1.40  │
  │ Orders service │──────┘   │ Users B  10.0.1.57  │
  │  (with client  │          │ Users C  10.0.1.61  │
  │  LB library)   │────────► └─────────────────────┘
  └────────────────┘ 2. picks B (round robin / least
                        requests) and calls it directly
```

| ✅ Pros | ❌ Cons |
|---|---|
| No extra network hop — call goes straight to the instance | Discovery + LB logic lives in every client, in every language |
| Client can do smart LB (latency-aware, zone-aware) | Library upgrades across all services are painful |
| No central proxy to become a bottleneck | Clients must cache the list and handle stale entries |

Examples: Netflix Eureka + Ribbon (Ribbon now in maintenance; Spring Cloud LoadBalancer replaced it), gRPC client-side load balancing with name resolvers, a sidecar proxy that does it on the app's behalf.

---

## Server-side discovery

The caller hits a stable address. A load balancer or router does the lookup.

```
  ┌────────────────┐   calls "users.internal:80"   ┌──────────────────┐
  │ Orders service │ ─────────────────────────────►│ Load balancer /  │
  └────────────────┘   (doesn't know any IPs)      │ router           │
                                                   └───┬────────▲─────┘
                                                       │        │ reads list
                                                       │   ┌────┴──────────┐
                                                       │   │   Registry    │
                                                       ▼   └───────────────┘
                                        Users A / Users B / Users C
```

| ✅ Pros | ❌ Cons |
|---|---|
| Clients are dumb and simple — any language works | Extra hop adds latency |
| LB logic in one place | LB must be highly available (else a [single point of failure](../../basics/03-core-scalability-concepts/04-single-point-of-failure.md)) |
| Easy to change routing without touching clients | One more piece of infrastructure to run |

Examples: AWS ALB/NLB in front of an autoscaling group, Kubernetes Services (kube-proxy), Consul + a proxy. See [Load Balancer](../../basics/06-building-blocks/01-load-balancer.md) for the balancing algorithms.

| | **Client-side** | **Server-side** |
|---|---|---|
| Who knows the instance list | Each caller | The router/LB |
| Extra network hop | ❌ No | ✅ Yes |
| Language-specific library | Needed | Not needed |
| Typical example | Eureka, gRPC resolvers | AWS ELB, Kubernetes Service |

A [Service Mesh](./04-service-mesh.md) blends the two: a proxy sits next to every app (so it's "client-side" from the network's view, no central hop), but the app itself stays dumb (like server-side).

---

## The registry itself

The registry is critical: if it's down or wrong, nothing can find anything. So registries are themselves replicated, distributed systems.

| Registry | Model | Notes |
|---|---|---|
| **Consul** (HashiCorp) | Strongly consistent (Raft) catalog + agents on every node | Built-in health checks, DNS interface (`users.service.consul`), HTTP API, KV store, multi-datacenter. |
| **etcd** | Strongly consistent (Raft) key-value store | Not a registry by itself, but used as one via leases + watches. It's the backing store for Kubernetes. |
| **ZooKeeper** | Strongly consistent (ZAB) | Classic choice; services register **ephemeral nodes** that vanish when their session dies. |
| **Netflix Eureka** | AP — favours availability | Peers replicate asynchronously; clients cache the registry. "Self-preservation mode" stops evicting instances if too many heartbeats are lost at once (likely a network issue, not mass death). |

This is a direct [CAP](../../basics/05-distributed-systems-theory/01-cap-theorem.md) choice. During a partition, a **CP** registry (Consul, etcd, ZooKeeper) may refuse writes on the minority side; an **AP** registry (Eureka) keeps answering but might return stale instances. Many argue AP is fine for discovery: a slightly stale list is better than no list, as long as clients retry on another instance. See [Raft & Paxos](../01-consensus-and-coordination/03-raft-and-paxos.md) and [Quorums](../01-consensus-and-coordination/02-quorums.md) for how the CP ones stay consistent.

---

## Health checks

A registry full of dead instances is worse than useless. Two ways to know an instance is alive:

```
PUSH (heartbeat / lease)                     PULL (active probe)

Instance ──"I'm alive" every 10s──► Registry  Registry/agent ──GET /health──► Instance
No heartbeat for 30s → removed                 3 failures in a row → marked unhealthy
(Eureka, etcd leases, ZK sessions)             (Consul checks, LB health checks, K8s probes)
```

| Check type | What it tells you |
|---|---|
| **Liveness** | "Is the process alive?" If not, restart it. |
| **Readiness** | "Can it serve traffic right now?" (warmed up, DB connected). If not, remove from rotation but don't kill it. |
| **Deep health check** | Also checks dependencies. Be careful: if the DB blips, *every* instance fails its check and gets pulled at once. |

Health checks are a form of [failure detection](../01-consensus-and-coordination/05-gossip-and-failure-detection.md) and share its trade-off: check too aggressively and you get false positives (flapping); too slowly and you send traffic to dead instances for longer. Callers should still use timeouts and retries because the registry is always a little behind reality.

---

## DNS-based discovery

The simplest registry is one everyone already has: **DNS**. Look up `users.internal` and get back the IPs of healthy instances. See [DNS](../../basics/01-networking-fundamentals/04-dns.md).

```
Orders ── "A record for users.service.consul?" ──► DNS (backed by registry)
       ◄── 10.0.1.40, 10.0.1.57, 10.0.1.61 ──────
```

| ✅ Pros | ❌ Cons |
|---|---|
| Works with every language and tool, zero libraries | **Caching**: clients/OSes/runtimes cache answers, sometimes ignoring TTL (the JVM historically cached aggressively) |
| Familiar, well understood | A records carry no port (SRV records do, but many clients ignore them) |
| | Little control over load balancing — clients often just take the first IP |
| | Long-lived connections (HTTP/2, gRPC) don't re-resolve on their own |

Low TTLs (a few seconds) help but increase DNS load. Consul, AWS Cloud Map, and Kubernetes CoreDNS all expose discovery over DNS.

---

## Kubernetes Services: discovery built in

Kubernetes is the most common place you'll see discovery today, and you mostly don't have to think about it.

```
                Service "users"  (stable virtual IP 10.96.0.15, DNS name
                  │               users.default.svc.cluster.local)
                  │  selector: app=users
                  ▼
     EndpointSlices: [10.244.1.7, 10.244.2.3, 10.244.3.9]  ◄── updated by the
                  │                                          control plane as pods
       kube-proxy on each node programs iptables/IPVS       start / stop / pass
       rules: traffic to 10.96.0.15 → one of the pod IPs    readiness probes
                  ▼
        Pod users-1     Pod users-2     Pod users-3
```

Step by step:

1. You create a **Service** with a label selector (`app=users`).
2. Kubernetes gives it a stable **ClusterIP** and a DNS name via CoreDNS.
3. The control plane watches pods matching the selector and keeps **EndpointSlices** up to date — only pods passing their **readiness probe** are included.
4. **kube-proxy** on every node turns the ClusterIP into routing rules that spread connections across pod IPs.
5. Orders simply calls `http://users` — no registry client, no IPs.

Variations:

- **Headless Service** (`clusterIP: None`): DNS returns the pod IPs directly, so the client picks (client-side discovery). Used for databases and gRPC clients that want per-pod connections.
- Load balancing is **per connection**, not per request. A long-lived gRPC/HTTP/2 connection sticks to one pod. A service mesh or client-side LB fixes this.

---

## Where it's used

| System | How it does discovery |
|---|---|
| **Kubernetes** | Services + EndpointSlices + CoreDNS, state stored in etcd. |
| **HashiCorp Consul** | Registry with health checks; DNS and HTTP interfaces; also backs Consul's service mesh. |
| **Netflix (historically)** | Eureka for registry + Ribbon for client-side LB. |
| **AWS** | Cloud Map (registry + DNS), ELB target groups (server-side), ECS service discovery. |
| **Apache Kafka (older versions), Hadoop, HBase** | ZooKeeper for membership and coordination (Kafka has since moved to KRaft). |
| **Istio / Linkerd** | Read Kubernetes' service data and push endpoints to sidecar proxies. |

---

## Gotchas

- **The registry is always slightly stale.** Always combine discovery with [timeouts and retries](../../basics/05-distributed-systems-theory/04-idempotency-retries-timeouts.md) to another instance.
- **Graceful shutdown matters.** On deploy, an instance should fail readiness and drain in-flight requests *before* it exits, or callers get errors during every rollout.
- **Don't make the registry a hard dependency on the hot path.** Clients should cache the last known list so a registry outage doesn't take everything down.
- **Deep health checks can cause mass eviction.** One shared dependency hiccup → every instance marked unhealthy → zero capacity.
- **DNS caching** in runtimes and long-lived connections silently defeat DNS-based discovery.
