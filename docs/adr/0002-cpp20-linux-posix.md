# 0002. Target C++20 on Linux POSIX Sockets and IPv4

Date: 2026-12-29

## Status

Accepted

## Context

The server is designed as a clean systems-programming project emphasizing direct ownership of OS file descriptors, explicit POSIX error handling, and modern C++20 value semantics (`std::span`, `std::string_view`, `std::optional`, `std::from_chars`, `std::chrono`). Supporting Windows Winsock, macOS kqueue/BSD socket differences, or dual-stack IPv6 address resolution would introduce platform abstraction layers, conditional compilation macros, and test matrix overhead unrelated to the core HTTP/1.1 and multithreading design goals.

## Decision

We standardize on **C++20** (`CMAKE_CXX_STANDARD 20`, `CMAKE_CXX_EXTENSIONS OFF`) compiled with **GCC 13** (primary) and **Clang 18** (secondary) under `-Wall -Wextra -Wpedantic` (and `-Werror` in CI/verification builds). The networking layer targets **Linux only** and **IPv4 only**, using POSIX sockets (`socket`, `accept4(..., SOCK_CLOEXEC)`, `poll`, `recv`, `send(..., MSG_NOSIGNAL)`), POSIX signal masks (`pthread_sigmask`, `sigtimedwait`), thread-safe `gmtime_r`, and Linux `eventfd(EFD_NONBLOCK | EFD_CLOEXEC)` directly without a cross-platform HAL.

## Consequences

- **Easier:** Minimal, readable networking code with zero `#ifdef _WIN32` shims; atomic `SOCK_CLOEXEC` and `EFD_CLOEXEC` prevent fd leaks cleanly; `MSG_NOSIGNAL` guarantees `SIGPIPE` safety on every send; `eventfd` uses a single fd rather than a 2-fd self-pipe for acceptor wakeup.
- **Harder:** The server will not compile on Windows or macOS without replacing `accept4`, `MSG_NOSIGNAL`, `eventfd`, and `syscall(SYS_gettid)`, and cannot bind or connect to IPv6 literals (`::1`) until IPv6 support is added.
- **Revisit trigger:** Revisit via a superseding ADR if cross-platform deployment or dual-stack IPv6 (`getaddrinfo` / `AF_INET6`) becomes a product requirement.
