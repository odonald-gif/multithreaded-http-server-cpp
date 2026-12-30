# Changelog

All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [0.1.0] - 2026-12-29

### Added

- **Core Library (`hs_core`) & CLI Entrypoint (`http_server`):** Zero-dependency C++20 multithreaded HTTP/1.1 server for Linux with `CMake` + `Ninja` build presets (`HS_WERROR`, `HS_SANITIZE=address|thread`, `HS_BUILD_TESTS`) and `hs::version()`.
- **Structured Logging (`hs::util::Logger`):** Mutex-serialized UTC logging (`gmtime_r`) with atomic log-level filtering (`debug`, `info`, `warn`, `error`, `off`) and pluggable sinks.
- **POSIX Networking Layer (`hs::net`):** Move-only RAII `Socket` (`SOCK_CLOEXEC`, `MSG_NOSIGNAL`, EINTR-safe `wait_readable`/`read_some`/`write_all`), IPv4 `TcpListener` + `connect_tcp` (`SO_REUSEADDR`, `TCP_NODELAY`, ephemeral port `0`), and non-copyable/non-movable Linux `eventfd` `WakeupFd`.
- **Bounded Thread Pool (`hs::core::ThreadPool`):** Fixed-size worker pool with bounded FIFO queue, non-blocking `try_submit`, worker exception containment, and idempotent `shutdown(Drain|DiscardPending)`.
- **Incremental RFC 9112 Request Parser (`hs::http::RequestParser`):** Split-anywhere streaming parser supporting `Content-Length`, `Transfer-Encoding: chunked` (with trailer validation), `Expect: 100-continue`, pipelined request remainders, configurable DoS size limits (`413`, `414`, `431`), and request-smuggling guards (`400`, `501`, `505`).
- **Response Builder (`hs::http::HttpResponse`):** Status phrases, thread-safe IMF-fixdate `Date` header, `Server: hs/0.1.0`, automatic `Content-Length`, and body suppression for `HEAD`, `1xx`, `204`, and `304`.
- **Router (`hs::http::Router`):** Exact and `:param` path-segment routing (literal-over-parameter precedence), `404`, `405` + sorted `Allow`, automatic `HEAD` fallback to `GET`, `OPTIONS` `204` + `Allow`, `501` for unknown methods, and handler exception containment (`500`).
- **Keep-Alive & Server Loop (`hs::server`):** HTTP/1.1 persistent connections and HTTP/1.0 opt-in keep-alive, per-connection request cap, idle timeout, slowloris `408 Request Timeout` defense, `503 Service Unavailable` + `Retry-After: 1` overload backpressure, and graceful `SIGINT`/`SIGTERM` shutdown via dedicated `sigtimedwait` thread and race-free active-socket registry.
- **Built-in Demo & Inspection Routes:** `GET /`, `GET /health`, `GET /info` (JSON live server metadata), `GET /demo` (self-contained interactive HTML dashboard), `POST /echo`, and `GET /hello/:name`.
- **Verification Matrix:** Zero-dependency C++20 unit & integration tests plus Python 3 stdlib E2E `tests/e2e/smoke_test.py` (23 CTest targets) verified across GCC Debug+`-Werror`, ASan+UBSan, TSan, Clang++ Debug+`-Werror`, and Release+E2E via `scripts/check_all.sh`.
- **Packaging, Container & CI:** Multi-stage `Dockerfile` (non-root `hs` runtime user + `HEALTHCHECK`), `.dockerignore`, `docker-compose.yml`, `Makefile`, `scripts/docker_smoke.sh`, and GitHub Actions workflow (`.github/workflows/ci.yml`) for matrix testing, container smoke testing, and tag-triggered GHCR publishing.
- **Documentation:** `docs/architecture.md` (including Mermaid diagrams and plain-English glossary), Architecture Decision Records (`docs/adr/0000`–`0005`), and `README.md`.
