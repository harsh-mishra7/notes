# Simulating Architectures Locally

## Goal
For each architecture, build it locally with Docker and simulate real traffic against it, using:
- Docker Compose
- Grafana k6
- Prometheus + Grafana
- Testcontainers

## Role of each tool
| Tool | Role |
|------|------|
| Docker Compose | Runs the architecture: app services, DB, cache, queue, load balancer (nginx/HAProxy) |
| k6 | Generates traffic: steady load, spike, soak, stress. Use `--out experimental-prometheus-rw` to push metrics to Prometheus |
| Prometheus + Grafana | Observability. Add cAdvisor for container CPU/memory and exporters for Postgres, Redis, etc. |
| Testcontainers | Automated behavior tests: failover, cache invalidation, idempotency, consistency. Not for load testing, so keep it separate from k6 |

## Suggested layout per architecture
```
architectures/<name>/
  README.md            # what it is, hypothesis, results, takeaways
  docker-compose.yml
  services/
  k6/                  # load, spike, soak scripts
  tests/               # Testcontainers tests
shared/
  observability/       # one common Prometheus/Grafana/cAdvisor stack + dashboards
```
Share a single observability stack across all architectures. Each architecture's compose file only attaches to it.

## Tips
1. **Write a hypothesis first** (e.g. "a read replica should double read throughput", "the cache should cut p95 from 200ms to 20ms"). Run the same k6 script on the baseline and the improved design, then compare.
2. **Set Compose resource limits** (`cpus`, `mem_limit`). Without them, services and the load generator fight over laptop resources and the numbers mean little.
3. **Test failure as well as load**: `docker stop` a replica, add latency with `tc` or Toxiproxy, kill the leader.
4. **Local results are relative.** The load generator shares the machine, so compare designs against each other, not against absolute numbers.
5. **Save evidence** (Grafana screenshots, k6 summaries) in each architecture's README.

## How to create the architecture
Hand-write the Docker Compose file. It is the easy way here:
- A typical architecture is 5-10 services, about 40-80 lines of YAML.
- Compose reads like an architecture diagram (services are boxes, `depends_on`/networks are arrows), so writing it teaches how the pieces connect.
- Most services are off-the-shelf images (nginx, postgres, redis, kafka, rabbitmq).

### Shortcuts
1. Copy a base compose file per architecture and change it. Never rewrite the shared observability stack.
2. Use a tiny stub app (about 20 lines of Node/Go) with `/read`, `/write`, `/slow` endpoints, run as N replicas with different env vars.
3. Use `docker compose up --scale app=3` for replicas.
4. Use Compose **profiles** (`--profile cache`, `--profile replica`) to toggle parts of a design, so one file covers baseline and improved versions.
5. An LLM can generate a first draft, but read and tweak it so you understand the topology.

### Not recommended (for now)
- Kubernetes, Helm, Terraform: overkill, lots of setup. Revisit when studying orchestration.
- GUI Compose generators: they hide the details you are trying to learn.

### Minimal example (LB, 2 apps, Postgres, Redis)
```yaml
services:
  nginx:
    image: nginx:alpine
    ports: ["8080:80"]
    volumes: ["./nginx.conf:/etc/nginx/nginx.conf:ro"]
    depends_on: [app]

  app:
    build: ./services/app
    deploy:
      replicas: 2
    environment:
      DB_URL: postgres://postgres:pass@db:5432/app
      REDIS_URL: redis://cache:6379
    depends_on: [db, cache]

  db:
    image: postgres:16
    environment:
      POSTGRES_PASSWORD: pass

  cache:
    image: redis:7
```
Run `docker compose up --build`, then point k6 at `localhost:8080`.

## Next step
Scaffold the first architecture (LB + 2 apps + Postgres + Redis) with the stub app, nginx config, shared observability stack, and a sample k6 script, to serve as a template for the rest.
