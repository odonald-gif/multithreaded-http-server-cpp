# 0003. Single Acceptor Thread Plus Bounded Worker Thread Pool

Date: 2026-12-29

## Status

Accepted

## Context

A multithreaded HTTP/1.1 server must handle concurrent clients, enforce backpressure under overload, support persistent keep-alive connections with timeouts, and shut down cleanly without dropping active sockets or leaking threads. Two primary architectures exist on Linux: (1) an event-driven non-blocking `epoll` / `io_uring` reactor multiplexing thousands of idle sockets on a few threads, or (2) a dedicated `poll()` acceptor thread dispatching accepted connections to a fixed-size bounded `ThreadPool` where each worker runs one connection's keep-alive loop using blocking socket I/O with sliced `poll()` timeouts.

## Decision

We adopt a **single acceptor thread + fixed-size bounded `ThreadPool`** synchronized with `std::mutex` and `std::condition_variable` (`hs::core::ThreadPool`):

- The acceptor thread runs `poll()` over two descriptors: the non-blocking `TcpListener` fd and a Linux `WakeupFd` (`eventfd`).
- Each accepted connection is registered in an active-fd registry and submitted via non-blocking `ThreadPool::try_submit`.
- When the bounded FIFO queue is full, the acceptor immediately returns `503 Service Unavailable` with `Connection: close` and `Retry-After: 1` (bounded by a 500 ms `SO_SNDTIMEO`) and closes the socket, avoiding unbounded memory growth or acceptor stalls.
- Each worker executes `serve_connection`, using `<= 100 ms` sliced `poll()` waits so `stopping_` is observed promptly while keeping connection state strictly local to one thread.
- An event-driven `epoll` / `io_uring` reactor is explicitly recorded as a non-goal for this iteration.

## Consequences

- **Easier:** Simple, linear per-connection control flow (`serve_connection`), straightforward TSan verification, predictable memory footprint bounded by `threads + max_queue`, and deterministic `503` overload behavior.
- **Harder:** Concurrent active keep-alive connections are bounded by `ServerConfig::threads` (each persistent connection occupies a worker thread until it closes or hits `keep_alive_timeout`), making this model unsuitable for C10K+ workloads with thousands of simultaneous idle connections.
- **Revisit trigger:** If the workload requires supporting thousands of concurrent idle keep-alive or long-polling connections per host, supersede this ADR with a non-blocking `epoll` or `io_uring` reactor that separates idle socket readiness from worker execution.
