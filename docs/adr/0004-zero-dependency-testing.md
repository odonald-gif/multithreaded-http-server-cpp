# 0004. Zero Third-Party Dependencies and In-Repo Test Harness

Date: 2026-12-29

## Status

Accepted

## Context

Pulling external test frameworks (GoogleTest, Catch2, doctest) or third-party HTTP/networking libraries via CMake `FetchContent` or system package managers introduces network dependencies during builds, version drift, sanitizer instrumentation mismatches, and extra license/supply-chain surface. For a focused C++20 systems project, the test runner requirements are small: auto-registered test cases, non-fatal `CHECK`/`CHECK_EQ`, fatal `REQUIRE`, exception assertions (`CHECK_THROWS_AS`), substring filtering, and CTest integration.

## Decision

We enforce a **zero third-party dependency** policy across production code and tests:

- Production targets (`hs_core`, `http_server`) depend solely on the C++20 standard library, `Threads::Threads`, and standard Linux/POSIX headers.
- Unit and integration tests use a lightweight, mutex-synchronized in-repo test harness (`tests/support/test_harness.hpp` and `tests/support/test_main.cpp`) linked with the exact same `hs_options` warning and sanitizer flags (`ASan+UBSan`, `TSan`) as `hs_core`.
- End-to-end binary smoke testing (`tests/e2e/smoke_test.py`) uses only the Python 3 standard library (`http.client`, `selectors`, `subprocess`, `socket`, `signal`).
- `FetchContent` and network fetches during configure, build, or test are prohibited.

## Consequences

- **Easier:** Completely offline, reproducible builds across GCC, Clang, ASan/UBSan, and TSan; zero external dependency compilation time; full sanitizer instrumentation of test support code with zero ABI mismatches.
- **Harder:** Advanced test-framework conveniences (parameterized test generators, rich matchers, XML JUnit reporters) are not available out of the box and must be written concisely in C++20 when needed.
- **Revisit trigger:** Revisit if the repository grows into a multi-team codebase requiring IDE-integrated JUnit/TAP reporting or property-based testing libraries.
