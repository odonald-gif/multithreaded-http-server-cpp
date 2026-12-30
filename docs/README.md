# Documentation

This directory holds the system architecture guide and Architecture Decision Records (ADRs) for the Multithreaded HTTP Server (C++20).

## Architecture Overview

- [architecture.md](architecture.md) — system layers, RAII and descriptor-registry ownership invariants, threading model, request lifecycle and data flow, security/timeout controls, and Mermaid diagrams.

## Architecture Decision Records (ADRs)

| ADR | Title | Status |
| --- | --- | --- |
| [0000](adr/0000-template.md) | ADR Template | Template |
| [0001](adr/0001-record-architecture-decisions.md) | Record Architecture Decisions | Accepted |
| [0002](adr/0002-cpp20-linux-posix.md) | Target C++20 on Linux POSIX Sockets and IPv4 | Accepted |
| [0003](adr/0003-acceptor-plus-thread-pool.md) | Single Acceptor Thread Plus Bounded Worker Thread Pool | Accepted |
| [0004](adr/0004-zero-dependency-testing.md) | Zero Third-Party Dependencies and In-Repo Test Harness | Accepted |
| [0005](adr/0005-cmake-glob-discovery.md) | CMake Convention-Based Glob Discovery | Accepted |
