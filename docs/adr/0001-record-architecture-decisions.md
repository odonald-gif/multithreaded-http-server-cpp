# 0001. Record Architecture Decisions

Date: 2026-12-29

## Status

Accepted

## Context

The Multithreaded HTTP Server (C++20) involves deliberate systems-programming trade-offs across target OS APIs, concurrency architecture, dependency policy, and build tooling. Recording these decisions alongside the repository preserves rationale for future contributors and prevents accidental drift.

## Decision

We will record significant architectural decisions as numbered Markdown files under `docs/adr/`, following the template in [0000-template.md](0000-template.md) (with `Status`, `Context`, `Decision`, and `Consequences` sections) and indexed in [docs/README.md](../README.md).

## Consequences

- Architectural trade-offs are version-controlled, reviewable, and easy to revisit when requirements evolve.
- Each major design choice (language/OS scope, threading model, testing strategy, CMake layout) receives a dedicated ADR during implementation.
- Existing ADRs are immutable once accepted; later reversals supersede prior ADRs rather than rewriting history.
