# 0005. CMake Convention-Based Glob Discovery

Date: 2026-12-29

## Status

Accepted

## Context

Maintaining explicit source and test file lists inside `CMakeLists.txt` creates a central merge-conflict bottleneck whenever multiple components and test suites are developed independently or in parallel waves. Every new `.cpp` or `_test.cpp` file would otherwise require editing `CMakeLists.txt`.

## Decision

We configure `CMakeLists.txt` to discover library sources and test binaries by directory convention using `file(GLOB_RECURSE ... CONFIGURE_DEPENDS)` and `file(GLOB ... CONFIGURE_DEPENDS)`:

- All `src/**/*.cpp` files except `src/main.cpp` are automatically compiled into the `hs_core` static library.
- Every `tests/unit/*_test.cpp` is registered as a CTest executable labeled `unit` (60 s timeout).
- Every `tests/integration/*_test.cpp` is registered as a CTest executable labeled `integration` (120 s timeout).
- Every `tests/e2e/*_test.py` is registered as a CTest target labeled `e2e` (120 s timeout), invoking `$<TARGET_FILE:Python3::Interpreter>` with `--binary $<TARGET_FILE:http_server>`.
- On GNU `HS_SANITIZE=thread` builds where `setarch` is available, CTest prefixes test commands with `setarch <arch> -R` (`ADDR_NO_RANDOMIZE`) so GCC 13's `libtsan` runs reliably on Linux kernels with 32-bit ASLR entropy (matching Clang 18's built-in `libtsan` behavior).

## Consequences

- **Easier:** Adding a new module or test file requires zero edits to `CMakeLists.txt`; `CONFIGURE_DEPENDS` instructs Ninja to re-check globs automatically before building; parallel development branches never collide on build scripts.
- **Harder:** Stray untracked `*.cpp` files left inside `src/` or `tests/` are automatically picked up by the build, and every test executable must follow the `*_test.cpp` / `*_test.py` naming convention.
- **Revisit trigger:** Revisit if the repository introduces optional platform-specific source files or multiple libraries with distinct link dependencies that cannot be expressed cleanly by directory layout.
