# Architecture

## Overview

`hs` (`http_server`) is a zero-dependency, multithreaded HTTP/1.1 server written in modern C++20 for Linux. It is structured as a single static core library (`hs_core`) plus a thin CLI entrypoint (`http_server`), built directly on POSIX sockets, Linux `eventfd`, and standard C++20 concurrency primitives.

### Explicit Non-Goals

The following capabilities are intentionally out of scope so the core networking, parsing, routing, and concurrency layers remain concise, auditable, and dependency-free:

- **TLS / HTTPS** (no OpenSSL, BoringSSL, or custom cryptographic transport)
- **HTTP/2 and HTTP/3 (QUIC)** (HTTP/1.0 and HTTP/1.1 only; other versions receive `505 HTTP Version Not Supported`)
- **IPv6** (IPv4 dotted-quad addresses, `localhost`, and `0.0.0.0` only)
- **Non-Linux portability** (Linux POSIX sockets, `accept4(SOCK_CLOEXEC)`, `MSG_NOSIGNAL`, and `eventfd` are used directly)
- **Event-driven `epoll` / `io_uring` reactor** (deliberately replaced by an acceptor + bounded worker pool; see [ADR 0003](adr/0003-acceptor-plus-thread-pool.md))
- **Static file serving** (no filesystem handler, MIME map, or path-traversal sandbox)
- **Content compression** (no `gzip` / `deflate` / `br` encoding or decoding)
- **Streaming / chunked responses** (responses are buffered in `HttpResponse::body` and framed with `Content-Length`)

---

## System Components & Ownership

The codebase is layered across five namespaces under `include/hs/` and `src/` with strict one-way dependencies:

| Layer / Namespace | Files | Responsibility |
| --- | --- | --- |
| `hs` / `hs::util` | `version.{hpp,cpp}`, `util/logger.{hpp,cpp}` | Build version reporting and mutex-serialized UTC structured logging (`gmtime_r`, atomic level filter) |
| `hs::net` | `net/socket.{hpp,cpp}`, `net/tcp_listener.{hpp,cpp}`, `net/wakeup.{hpp,cpp}` | Move-only RAII `Socket`, IPv4 `TcpListener` + `connect_tcp`, non-copyable/non-movable Linux `WakeupFd` (`eventfd`) |
| `hs::core` | `core/thread_pool.{hpp,cpp}` | Fixed-size worker pool with bounded FIFO `std::deque`, non-blocking `try_submit`, exception containment, and idempotent `shutdown(Drain\|DiscardPending)` |
| `hs::http` | `http/{headers,request,parser,status,response,router}.{hpp,cpp}` | Case-insensitive `Headers`, percent-decoded `HttpRequest`, incremental RFC 9112 `RequestParser` (Content-Length + chunked), IMF-fixdate `HttpResponse`, and `:param` `Router` |
| `hs::server` | `server/{config,keep_alive,connection,server}.{hpp,cpp}`, `src/main.cpp` | CLI config, HTTP/1.0 & HTTP/1.1 keep-alive policy, `serve_connection` loop, `HttpServer` acceptor + graceful drain, and `sigtimedwait` signal entrypoint |

### RAII Ownership & Descriptor Safety

- **`hs::net::Socket`** is a move-only RAII owner of a single file descriptor (`fd_`). All sockets are created with `SOCK_CLOEXEC`. `Socket::close()` calls `::close(fd_)` exactly once without retrying `EINTR` (on Linux, `close(2)` always releases the descriptor, so retrying risks closing a descriptor reused by another thread).
- **`hs::net::WakeupFd`** is non-copyable and non-movable so the acceptor `poll()` loop and concurrent `HttpServer::stop()` callers always reference a stable `eventfd` descriptor for the lifetime of `HttpServer`.
- **`HttpServer` Active-Socket Registry Invariant:** When the acceptor accepts a client socket, it wraps the `Socket` in a `std::shared_ptr<net::Socket>`, inserts its raw `fd` into `active_fds_` (and increments `active_count_`) under `registry_mutex_` **before** calling `pool_->try_submit(...)` (with an RAII rollback guard if `try_submit` returns `false` or throws). When the worker finishes `serve_connection`, its RAII exit guard acquires `registry_mutex_`, erases `fd` from `active_fds_`, decrements `active_count_`, releases `registry_mutex_`, and **only then** calls `sock->close()`. Because graceful drain invokes `::shutdown(fd, SHUT_RDWR)` while holding `registry_mutex_`, a descriptor can never be shut down concurrently with or after `::close(fd)`, eliminating the POSIX fd-reuse race.
- **PIMPL Stability:** `RequestParser` and `Router` hide internal state behind `std::unique_ptr<Impl>` with out-of-line Rule-of-5 special members, preserving binary/header stability while remaining copyable and movable.

---

## Threading Model

A running `http_server` process consists of three thread roles:

1. **Main / Acceptor Thread (`HttpServer::run()`):** Multiplexes `listener_->fd()` and `wakeup_.fd()` via POSIX `poll(2)` with a 250 ms timeout. Accepted connections are handed to `ThreadPool::try_submit` without blocking. If the pool queue is full, the acceptor writes `503 Service Unavailable` inline (bounded by a 500 ms `SO_SNDTIMEO`) and closes the socket immediately.
2. **Fixed Worker Threads (`hs::core::ThreadPool`):** Spawned once during `HttpServer::start()` (`threads == 0` resolves to `max(1, std::thread::hardware_concurrency())`). Workers wait on a `std::condition_variable` guarded by `mutex_`, pop tasks in FIFO order, and run one accepted connection's entire keep-alive loop inside `serve_connection`. Task exceptions are caught, logged via `hs::util::log_error`, and never terminate a worker. Worker joins are serialized under a separate `join_mutex_` so concurrent `shutdown()` calls wait cleanly, while a `thread_local` pointer rejects self-shutdown from a worker with `std::logic_error`.
3. **Dedicated Signal Thread (`src/main.cpp`):** Before `HttpServer::start()` spawns any threads, `main()` ignores `SIGPIPE` (`SIG_IGN`) and blocks `SIGINT`/`SIGTERM` via `pthread_sigmask(SIG_BLOCK, ...)`, so all pool workers inherit the blocked mask. A dedicated signal thread loops on `sigtimedwait` (100 ms interval checking an atomic `done` flag) and calls `server.stop()` on `SIGINT`/`SIGTERM`.

### Lock Ordering

Locks are never nested across subsystems:

- `HttpServer::registry_mutex_` protects only `active_fds_` and `active_cv_` (released before `try_submit`, before `sock->close()`, and before `pool_->shutdown()`).
- `ThreadPool::mutex_` protects only `queue_`, `stopping_`, and `discard_pending_` (released before running or destroying tasks and before acquiring `join_mutex_`).
- `Logger::mutex_` protects only sink invocation and `stderr` writes (checked after an atomic `level_` fast-path load).

---

## Request Lifecycle & Data Flow

1. **Accept & Backpressure:** `poll()` signals `POLLIN` on `listener_`. `TcpListener::accept(0ms)` runs `accept4(..., SOCK_CLOEXEC)` and sets `TCP_NODELAY`. `HttpServer` registers the fd and calls `pool_->try_submit(...)`. If saturated, it writes `503 Service Unavailable` + `Connection: close` + `Retry-After: 1` and closes.
2. **Incremental Read & Pipelining (`serve_connection`):** The worker maintains a sliding input buffer (`pending` + `offset`) and feeds any unread buffered bytes into `RequestParser` **before** calling `wait_readable()`, ensuring pipelined requests that arrive in the same `recv()` chunk are served strictly in order without blocking.
3. **Incremental Parsing (`RequestParser`):** Consumes bytes across `LeadingCrLf` -> `RequestLine` -> `Headers` -> `BodyFixed` or `ChunkSizeLine`/`ChunkData`/`ChunkTrailers` -> `Complete` (or sticky `Error`). Stops consuming immediately at request boundaries so trailing pipelined bytes remain intact.
4. **Expectation Handling:** If headers complete on HTTP/1.1 with `Expect: 100-continue` and a pending body, `serve_connection` emits `HTTP/1.1 100 Continue\r\n\r\n` once before continuing to read the body.
5. **Routing (`Router::dispatch`):** Clears `path_params`, rejects `Method::Unknown` with `501`, matches literal and `:param` path segments (with registration-order-independent literal-over-param precedence), populates `request.path_params`, handles `HEAD`-to-`GET` fallback, `OPTIONS` (`204` + sorted `Allow`), `405` + sorted `Allow`, `404`, and catches handler exceptions into `500` + `log_error`.
6. **Keep-Alive & Serialization:** `should_keep_alive` and `apply_connection_headers` apply RFC 9112 persistence rules (`HTTP/1.1` persistent by default unless `Connection: close`; `HTTP/1.0` opt-in `Connection: keep-alive`; close at `max_requests_per_connection` or when `stopping_` is set). `HttpResponse::serialize(include_body)` adds IMF-fixdate `Date`, `Server: hs/<version>`, and `Content-Length`, suppressing bodies for `HEAD`, `1xx`, `204`, and `304`.
7. **Write & Loop:** `Socket::write_all` sends the response with `MSG_NOSIGNAL` handling partial writes and `EINTR`. If keep-alive continues, the parser resets and the loop processes leftover pipelined bytes or waits in `<= 100 ms` `poll()` slices.

### Built-in Routes (`src/main.cpp`)

The default `http_server` executable registers six demonstration routes before starting `HttpServer`:

| Method & Pattern | Content-Type | Behavior |
| --- | --- | --- |
| `GET /` | `text/plain; charset=utf-8` | Returns `"Hello from hs\n"` (`200 OK`) |
| `GET /health` | `text/plain; charset=utf-8` | Liveness probe returning `"ok\n"` (`200 OK`) |
| `GET /info` | `application/json` | Live server metadata (`name`, `version`, `port`, `active_connections`, `endpoints`) read safely from atomic `HttpServer` accessors |
| `GET /demo` | `text/html; charset=utf-8` | Self-contained interactive HTML/CSS/JS dashboard exercising `/info`, `/health`, `/hello/:name`, and `/echo` with zero external assets |
| `POST /echo` | Mirrors request `Content-Type` | Echoes the decoded request body verbatim (defaulting to `text/plain; charset=utf-8`) |
| `GET /hello/:name` | `text/plain; charset=utf-8` | Demonstrates `:param` extraction, returning `"Hello, <name>!\n"` |

---

## Error Handling, Timeouts & Security

- **Request-Smuggling Guards (RFC 9112):** Rejects simultaneous `Content-Length` and `Transfer-Encoding` (`400`), conflicting duplicate or comma-separated `Content-Length` (`400`), non-digit/signed/overflowing `Content-Length` (`400`), duplicate `chunked` (`400`), HTTP/1.0 `Transfer-Encoding` (`400`), unsupported `Transfer-Encoding` (`501`), whitespace before header colon (`400`), `obs-fold` continuation lines (`400`), bare CR and NUL bytes (`400`), missing or duplicate `Host` on HTTP/1.1 (`400`), non-origin-form targets (`400`), and malformed or NUL-decoding `%XX` sequences (`400`, single-pass decode only).
- **Resource & DoS Limits:** Enforces streaming bounds before newline completion for `max_request_line` (default 8 KiB -> `414`), `max_header_bytes` (default 16 KiB -> `431`), `max_headers` (default 100 -> `431`), and `max_body` (default 1 MiB -> `413` on both fixed and decoded chunked payloads). Body pre-reservation is capped at 64 KiB to prevent memory amplification from declared `Content-Length` headers.
- **Slowloris & Idle Timeouts:** Idle connections (no partial request bytes) time out silently after `keep_alive_timeout` (default 5 s) or initial `header_timeout` (default 10 s). Once any byte of a request arrives, a fixed `request_deadline = first_byte + header_timeout` runs until request completion; expiry sends `408 Request Timeout` + `Connection: close`.
- **SIGPIPE & Disconnect Safety:** `SIGPIPE` is ignored globally and all sends pass `MSG_NOSIGNAL`. `serve_connection` is `noexcept`, catching `EPIPE`/`ECONNRESET` and closing cleanly.
- **Graceful Shutdown & Drain:** `server.stop()` sets atomic `stopping_` and writes to `WakeupFd`. The acceptor exits `poll()`, closes `listener_`, and waits on `active_cv_` up to `shutdown_grace` (default 5 s) while idle workers notice `stopping_` within `<= 100 ms` and in-flight requests finish with `Connection: close`. Any connections still active after `shutdown_grace` are forcibly unblocked via `::shutdown(fd, SHUT_RDWR)` under `registry_mutex_`, followed by `ThreadPool::shutdown(Drain)`.

---

## Diagrams

### Component Data Flow

```mermaid
flowchart LR
    Client["HTTP/1.1 Client"] -->|"TCP IPv4"| Listener["TcpListener (poll + accept4)"]
    Sig["Signal Thread (sigtimedwait)"] -->|"server.stop()"| Wakeup["WakeupFd (eventfd)"]
    Wakeup -->|"POLLIN"| Listener
    Listener -->|"try_submit"| Pool["Bounded ThreadPool (FIFO queue)"]
    Listener -.->|"Queue full"| S503["503 Service Unavailable + Retry-After: 1"]
    Pool -->|"Worker"| Conn["serve_connection (sliced poll + pipelining)"]
    Conn --> Parser["RequestParser (RFC 9112 + chunked)"]
    Parser -->|"HttpRequest"| Router["Router (exact + :param)"]
    Router -->|"HttpResponse"| Resp["HttpResponse::serialize (Date/Server/CL)"]
    Resp -->|"write_all (MSG_NOSIGNAL)"| Client
```

### Keep-Alive & Graceful Shutdown Sequence

```mermaid
sequenceDiagram
    participant C as Client
    participant A as Acceptor (HttpServer::run)
    participant W as Worker (serve_connection)
    participant S as Signal Thread

    C->>A: TCP connect
    A->>A: Register fd under registry_mutex_
    A->>W: pool.try_submit(connection task)
    C->>W: GET /hello/world HTTP/1.1
    W->>C: 200 OK (Keep-Alive)
    Note over W: Idle poll() in <=100 ms slices
    S->>A: SIGTERM -> server.stop() -> WakeupFd.notify()
    A->>A: Exit poll(), close listener
    A->>A: Wait on active_cv_ up to shutdown_grace
    W->>W: Observe stopping_ == true while idle
    W->>W: Erase fd under registry_mutex_, then close(fd)
    W->>A: active_cv_.notify_all()
    A->>A: pool.shutdown(Drain) -> exit 0
```

---

## Glossary (for non-systems readers)

- **TCP socket:** A two-way network endpoint managed by the operating system that delivers an ordered, reliable stream of bytes between a client and a server.
- **File descriptor (fd):** A small integer handle the Linux kernel gives a process to refer to an open file, socket, or kernel event object.
- **`poll()`:** A POSIX system call that puts a thread to sleep until one or more file descriptors become ready to read/write or a timeout expires, avoiding wasteful busy-waiting.
- **`eventfd`:** A lightweight Linux kernel counter exposed as a single file descriptor that lets one thread immediately wake another thread sleeping inside `poll()`.
- **Thread pool:** A fixed set of pre-spawned worker threads pulling jobs from a shared bounded queue so the server avoids creating and destroying OS threads per connection.
- **Keep-alive:** Reusing an already open TCP connection for multiple sequential HTTP requests instead of paying the TCP handshake cost on every request.
- **HTTP/1.1 request/response:** A text-framed message exchange consisting of a start line (method/path or status code), `Name: Value` headers, a blank line (`\r\n\r\n`), and an optional body.
- **`Content-Length`:** An HTTP header declaring the exact byte length of the message body so the receiver knows where one message ends and the next begins.
- **Chunked transfer encoding:** An HTTP/1.1 body framing format (`Transfer-Encoding: chunked`) that streams a body as hexadecimal size-prefixed chunks terminated by a `0`-length chunk.
- **Request smuggling:** An attack that exploits ambiguous length headers (such as conflicting `Content-Length` and `Transfer-Encoding`) to desynchronize proxies and servers over message boundaries.
- **Slowloris:** A denial-of-service technique that trickles partial HTTP headers slowly to tie up worker threads indefinitely unless strict header-completion deadlines (`408 Request Timeout`) are enforced.
- **Sanitizer (ASan/UBSan/TSan):** Compiler-injected runtime checks that catch memory errors (AddressSanitizer), undefined C++ behavior (UndefinedBehaviorSanitizer), and multithreaded data races (ThreadSanitizer) during tests.
- **RAII (Resource Acquisition Is Initialization):** A C++ idiom tying resource ownership (such as sockets, locks, or memory) to object lifetimes so destructors automatically clean up on every exit path.
