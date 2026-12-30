# hs — a multithreaded HTTP/1.1 server in C++20

[![CI](https://github.com/odonald-gif/multithreaded-http-server-cpp/actions/workflows/ci.yml/badge.svg)](https://github.com/odonald-gif/multithreaded-http-server-cpp/actions/workflows/ci.yml)
![C++20](https://img.shields.io/badge/C%2B%2B-20-blue.svg)
[![License: MIT](https://img.shields.io/badge/License-MIT-green.svg)](LICENSE)

## What is this?

`hs` (`http_server`) is a from-scratch, multithreaded HTTP/1.1 web server written in **3,826 lines of modern C++20** (`include/` + `src/`) for Linux with **zero third-party dependencies** — no Boost, no libcurl, no external HTTP parsers, and no external test frameworks. Every layer from raw POSIX TCP sockets and `eventfd` wakeups to RFC 9112 request parsing, routing, keep-alive timeouts, and graceful shutdown is implemented directly on the C++20 standard library and Linux system calls.

Think of `hs` like a well-run restaurant:

- **Listener (`TcpListener`) — the host at the door:** greets every incoming TCP connection and checks whether there is room in the waiting area.
- **Thread pool (`ThreadPool`) — the waiters (one per active table/connection):** a fixed crew serving tables from a bounded queue; if the queue is full, new arrivals get a polite `503 Service Unavailable` instead of crashing the kitchen.
- **Parser (`RequestParser`) — the order pad:** reads raw bytes incrementally (even one byte at a time) into a structured request and rejects malformed or smuggling-prone orders immediately.
- **Router (`Router`) — the menu:** matches the HTTP method and path (including `/hello/:name` parameters) to the right handler, or answers `404` / `405` / `501`.
- **Response builder (`HttpResponse`) — plating:** formats the status line, `Date`, `Server`, `Content-Length`, and body into a standards-compliant HTTP/1.1 response.
- **Keep-alive (`serve_connection`) — the same table orders again:** reuses an open TCP connection across back-to-back requests (including pipelined bursts) without paying for a new TCP handshake each time.
- **Graceful shutdown (`WakeupFd` + signal thread) — last call:** on `SIGINT`/`SIGTERM`, stops seating new tables, finishes in-flight orders within a grace window, and exits cleanly with code `0`.

## Try it in 60 seconds

### One command (no clone, no build)

```bash
docker run --rm -p 8080:8080 ghcr.io/odonald-gif/multithreaded-http-server-cpp:v0.1.0
```

### Build locally with Docker

```bash
docker build -t hs . && docker run --rm -p 8080:8080 hs
```

### With Docker Compose

```bash
docker compose up
```

### Without Docker (Linux, GCC 13+ or Clang 18+, CMake >= 3.20, Ninja)

```bash
make build && make run
```

Then open **[http://localhost:8080/demo](http://localhost:8080/demo)** in your browser for a self-contained interactive console served directly by `hs`, or poke it from the terminal:

```bash
curl -i http://127.0.0.1:8080/health
curl -i http://127.0.0.1:8080/info
curl -i http://127.0.0.1:8080/hello/world
curl -i -X POST -H "Content-Type: text/plain" -d "ping" http://127.0.0.1:8080/echo
```

![hs interactive demo console](docs/images/demo.png)

Run `make help` to see all shortcuts (`build`, `test`, `check`, `run`, `docker`, `docker-run`, `docker-check`, `bench`, `clean`), or `./build/release/http_server --help` for CLI flags (`--host`, `--port`, `--threads`, `--max-queue`, `--keep-alive-ms`, `--header-timeout-ms`, `--max-requests`, `--max-body-bytes`, `--log-level`).

## What it can do

The `http_server` binary ships with six built-in demonstration routes:

| Method & Path | Content-Type | Response |
| --- | --- | --- |
| `GET /` | `text/plain; charset=utf-8` | `Hello from hs\n` |
| `GET /health` | `text/plain; charset=utf-8` | `ok\n` (also used by Docker `HEALTHCHECK`) |
| `GET /info` | `application/json` | Live JSON metadata (`name`, `version`, `port`, `active_connections`, `endpoints`) |
| `GET /demo` | `text/html; charset=utf-8` | Self-contained interactive HTML/CSS/JS demo dashboard (zero external URLs) |
| `POST /echo` | Mirrors request `Content-Type` | Echoes the decoded request body verbatim |
| `GET /hello/:name` | `text/plain; charset=utf-8` | Path-parameter greeting (`Hello, <name>!\n`) |

**Protocol support at a glance:** automatic `HEAD` via `GET` fallback (matching `Content-Length` with suppressed body), `OPTIONS` `204` + sorted `Allow`, `404` Not Found, `405` Method Not Allowed + `Allow`, strict error & DoS responses (`400`, `408`, `413`, `414`, `431`, `501`, `503` + `Retry-After: 1`, `505`), persistent HTTP/1.1 & opt-in HTTP/1.0 keep-alive with pipelining, `Transfer-Encoding: chunked` decoding, and `Expect: 100-continue`.

## How it works

```mermaid
flowchart LR
    Client["HTTP/1.1 Client"] -->|"TCP IPv4"| Accept["TcpListener (poll + accept4)"]
    Sig["Signal Thread (SIGINT/SIGTERM)"] -->|"server.stop()"| Wakeup["WakeupFd (eventfd)"]
    Wakeup -->|"POLLIN wakeup"| Accept
    Accept -->|"try_submit"| Pool["Bounded ThreadPool"]
    Accept -.->|"Queue full"| S503["503 Service Unavailable"]
    Pool -->|"Worker"| Parse["RequestParser (RFC 9112)"]
    Parse -->|"HttpRequest"| Route["Router (:param)"]
    Route -->|"HttpResponse"| Build["HttpResponse::serialize"]
    Build -->|"write_all (MSG_NOSIGNAL)"| Client
    Build -.->|"Keep-alive loop"| Parse
```

1. **Accept & backpressure:** One acceptor thread multiplexes the listening socket and a Linux `eventfd` (`WakeupFd`) with `poll(2)`. Accepted sockets get `SOCK_CLOEXEC` and `TCP_NODELAY`, are recorded in a mutex-guarded active-fd registry, and are dispatched via non-blocking `ThreadPool::try_submit`; if the bounded queue is full, the acceptor immediately returns `503 Service Unavailable` + `Retry-After: 1`.
2. **Incremental parsing & pipelining:** Each worker reads into a sliding 4 KiB buffer and feeds unread bytes into `RequestParser` before blocking on `poll()`, serving pipelined requests strictly in order and decoding both `Content-Length` and `Transfer-Encoding: chunked` bodies while enforcing RFC 9112 smuggling and size limits.
3. **100-Continue & slowloris defense:** If HTTP/1.1 headers include `Expect: 100-continue` with a pending body, the worker emits `HTTP/1.1 100 Continue` once. Idle sockets time out silently (`--keep-alive-ms`), while stalled partial requests hit a hard deadline (`--header-timeout-ms`) and receive `408 Request Timeout`.
4. **Routing & safety:** `Router::dispatch` matches exact and `:param` routes (literal segments beat parameters regardless of registration order), handles `HEAD` fallback and `OPTIONS`, and catches handler exceptions into logged `500` responses.
5. **Serialization & keep-alive loop:** `HttpResponse::serialize` attaches a thread-safe IMF-fixdate `Date` (`gmtime_r`), `Server: hs/0.1.0`, and `Content-Length`, then sends with `MSG_NOSIGNAL`. Persistent connections reset the parser and loop until `Connection: close`, `--max-requests`, timeout, or server stop.
6. **Race-free graceful shutdown:** `main()` blocks `SIGINT`/`SIGTERM` before spawning threads and runs a dedicated `sigtimedwait` thread. Calling `server.stop()` triggers `WakeupFd`, exits `poll()`, closes the listener, waits up to `shutdown_grace` (5 s) for active workers, unblocks stragglers via `shutdown(SHUT_RDWR)` under the active-fd registry lock (preventing fd-reuse races), and drains the pool cleanly.

Deep-dive docs: [docs/architecture.md](docs/architecture.md) (including a plain-English **Glossary for non-systems readers**) and [docs/README.md](docs/README.md) (ADR index).

## Quality & tests

Run the full 5-configuration compiler and sanitizer matrix with `make check` (`bash scripts/check_all.sh`), and verify the multi-stage container end to end with `make docker-check` (`bash scripts/docker_smoke.sh`):

| # | Configuration | Build Directory | Compiler / Flags | Tests Passed |
| --- | --- | --- | --- | --- |
| 1 | Debug + `-Werror` | `build/check/debug` | GCC 13, `-Wall -Wextra -Wpedantic -Werror` | **23 / 23** (20 unit, 2 integration, 1 E2E) |
| 2 | ASan + UBSan | `build/check/asan` | GCC 13, `-fsanitize=address,undefined -fno-sanitize-recover=all` | **23 / 23** |
| 3 | TSan | `build/check/tsan` | GCC 13, `-fsanitize=thread` (auto `setarch -R`) | **23 / 23** |
| 4 | Clang + `-Werror` | `build/check/clang` | Clang 18, `-Wall -Wextra -Wpedantic -Werror` | **23 / 23** |
| 5 | Release + E2E | `build/check/release` | GCC 13 `-O3`, `-Werror`, full suite + E2E smoke | **23 / 23** (+ `1/1` `e2e`) |

- Zero compiler warnings on GCC 13 and Clang 18 under `-Wall -Wextra -Wpedantic -Werror`.
- Zero memory, undefined-behavior, or data-race findings under ASan, UBSan, and TSan (including multithreaded thread-pool stress tests and 64-client integration concurrency tests).

## Performance

Measured on **2026-12-29** against the Release binary (`--host 127.0.0.1 --port 8080 --threads 4`) using the included zero-dependency Python 3 keep-alive benchmark (`scripts/bench.py`):

- **Hardware:** AMD Ryzen 5 PRO 5650U with Radeon Graphics
- **OS / Kernel:** Linux Mint 22.3 (Linux `7.0.0-30-generic`)
- **Compiler:** `g++ (Ubuntu 13.3.0-6ubuntu2~24.04.2) 13.3.0` (`-DCMAKE_BUILD_TYPE=Release -DHS_WERROR=ON`)

| Metric | Value (`32` connections, `4,000` requests, `50` warmup) |
| --- | --- |
| Target | `GET http://127.0.0.1:8080/health` |
| Elapsed time | `0.463 s` |
| Throughput | **8,645.7 req/s** |
| Succeeded / Errors | `4000 / 0` (all `200 OK`) |
| Latency `p50` | `0.338 ms` |
| Latency `p95` | `1.356 ms` |
| Latency `p99` | `146.732 ms` |
| Latency `mean` / `max` | `3.363 ms` / `329.035 ms` |

Reproduce locally:

```bash
cmake -S . -B build/check/release -G Ninja -DCMAKE_BUILD_TYPE=Release -DHS_WERROR=ON
cmake --build build/check/release --target http_server -j"$(nproc)"
./build/check/release/http_server --host 127.0.0.1 --port 8080 --threads 4 &
SRV=$!
sleep 0.3
python3 scripts/bench.py --url http://127.0.0.1:8080/health --connections 32 --requests 4000
kill -TERM "$SRV" && wait "$SRV"
```

*(Or start the server in one terminal with `make run` and run `make bench` in another.)*

> **Caveats:** `scripts/bench.py` uses Python's `http.client` across threads (subject to interpreter and GIL overhead; `wrk` was not installed on the test machine), so true C++ server capacity is higher — run a native tool like `wrk -t4 -c32 -d10s http://127.0.0.1:8080/health` for ceiling measurements. Because `hs` assigns one worker thread per active keep-alive connection (`ADR 0003`), testing 32 persistent connections against 4 workers intentionally queues 28 connections behind the active 4 until each finishes its 100-request keep-alive cap, which drives the `p99`/`max` tail latency. When benchmarking inside Docker, expect extra loopback NAT/VM overhead on Docker Desktop (macOS/Windows) compared to native Linux Docker Engine.

## Project layout

```text
.
├── CMakeLists.txt             # C++20 build system, sanitizer presets, CTest glob discovery
├── Makefile                   # One-command build, test, check, Docker, and benchmark shortcuts
├── Dockerfile                 # Multi-stage Ubuntu 24.04 build + minimal non-root runtime image
├── docker-compose.yml         # Local one-command container launch
├── CHANGELOG.md               # Release history
├── .github/workflows/ci.yml   # GitHub Actions matrix, Docker smoke, and tag GHCR publish
├── include/hs/                # Public C++20 headers (util, net, core, http, server, version)
├── src/                       # hs_core static library implementation and main.cpp entrypoint
├── tests/
│   ├── support/               # Zero-dependency C++20 test harness
│   ├── unit/                  # 20 unit, fuzz/robustness, and TSan stress test suites
│   ├── integration/           # Walking-skeleton and full in-process TCP integration suites
│   └── e2e/smoke_test.py      # Python 3 stdlib live-binary smoke test
├── scripts/
│   ├── check_all.sh           # 5-configuration compiler & sanitizer verification matrix
│   ├── docker_smoke.sh        # Container build, endpoint, and graceful-SIGTERM smoke test
│   └── bench.py               # Python 3 stdlib concurrent keep-alive benchmark
└── docs/
    ├── README.md              # Documentation & ADR index
    ├── architecture.md        # Architecture guide, Mermaid diagrams, and glossary
    └── adr/                   # Architecture Decision Records (0000–0005)
```

## Design decisions

Architecture Decision Records live in [docs/adr/](docs/README.md):

- [ADR 0002 — C++20, Linux POSIX Sockets & IPv4](docs/adr/0002-cpp20-linux-posix.md)
- [ADR 0003 — Single Acceptor Thread Plus Bounded Worker Thread Pool](docs/adr/0003-acceptor-plus-thread-pool.md)
- [ADR 0004 — Zero Third-Party Dependencies and In-Repo Test Harness](docs/adr/0004-zero-dependency-testing.md)
- [ADR 0005 — CMake Convention-Based Glob Discovery](docs/adr/0005-cmake-glob-discovery.md)

Key engineering decisions:

- **Platform & toolchain:** C++20 (`GCC 13` primary, `Clang 18` secondary), Linux-only POSIX sockets + `eventfd`, IPv4 only.
- **Concurrency model:** One `poll()` acceptor + fixed-size bounded `ThreadPool` (one task per keep-alive connection, inline `503` + `Retry-After: 1` on queue saturation); `epoll`/`io_uring` reactor explicitly deferred.
- **Zero dependencies:** Zero third-party dependencies in production and tests (in-repo C++20 test harness + Python 3 stdlib E2E; no `FetchContent` or network calls during builds).
- **Build discovery:** Convention-based `file(GLOB_RECURSE ... CONFIGURE_DEPENDS)` discovery in `CMakeLists.txt` so new modules/tests require zero build-file edits.
- **Verification isolation:** Isolated per-check build directories (`build/check/*`) with serial verification gates and sanitizer builds.
- **License:** MIT License (`Copyright (c) 2026 Obama Allen Donald`).

## Limits & non-goals

The following are intentionally out of scope for `v0.1.0` to keep the codebase compact, auditable, and dependency-free:

- **TLS / HTTPS** (no OpenSSL/BoringSSL transport layer)
- **HTTP/2 and HTTP/3 (QUIC)** (HTTP/1.0 and HTTP/1.1 only; other versions receive `505`)
- **IPv6** (IPv4 dotted-quad, `localhost`, and `0.0.0.0` only)
- **Event-driven `epoll` / `io_uring` reactor** (concurrent persistent connections are bounded by `--threads`)
- **Static file serving** (no filesystem handler, MIME map, or path-traversal sandbox)
- **Content compression** (no `gzip` / `deflate` / `br`)
- **Streaming / chunked responses** (responses are buffered and framed with `Content-Length`)

## Roadmap

- TLS / HTTPS termination via OpenSSL (optional CMake toggle)
- Non-blocking `epoll` reactor separating idle keep-alive sockets from worker threads
- Sandboxed static file server with MIME type detection and `ETag`/`If-None-Match`
- HTTP/2 framing and multiplexed streams
- `libFuzzer` / AFL++ continuous fuzzing harness for `RequestParser`
- Prometheus-compatible `/metrics` endpoint (request counts, latency histograms, queue depth)
- Dual-stack IPv6 (`AF_INET6` / `getaddrinfo`) support

## License

Licensed under the [MIT License](LICENSE). Copyright (c) 2026 Obama Allen Donald.
