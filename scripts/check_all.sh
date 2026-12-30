#!/usr/bin/env bash
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$REPO_ROOT"

JOBS="$(nproc 2>/dev/null || echo 4)"

for tool in cmake ninja ctest g++ clang++ python3; do
  if ! command -v "$tool" >/dev/null 2>&1; then
    echo "ERROR: required tool '$tool' not found in PATH" >&2
    exit 1
  fi
done

echo "============================================================"
echo "hs full verification matrix (jobs=$JOBS)"
echo "============================================================"

echo ""
echo "[1/5] Debug + Werror (GCC) -> build/check/debug"
cmake -S . -B build/check/debug -G Ninja \
  -DCMAKE_BUILD_TYPE=Debug \
  -DHS_WERROR=ON \
  -DHS_BUILD_TESTS=ON
cmake --build build/check/debug -j "$JOBS"
ctest --test-dir build/check/debug --output-on-failure --no-tests=error --timeout 180

echo ""
echo "[2/5] ASan + UBSan (GCC) -> build/check/asan"
cmake -S . -B build/check/asan -G Ninja \
  -DCMAKE_BUILD_TYPE=Debug \
  -DHS_WERROR=ON \
  -DHS_SANITIZE=address \
  -DHS_BUILD_TESTS=ON
cmake --build build/check/asan -j "$JOBS"
ASAN_OPTIONS=halt_on_error=1:abort_on_error=1 \
UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
  ctest --test-dir build/check/asan --output-on-failure --no-tests=error --timeout 240

echo ""
echo "[3/5] TSan (GCC) -> build/check/tsan"
cmake -S . -B build/check/tsan -G Ninja \
  -DCMAKE_BUILD_TYPE=Debug \
  -DHS_WERROR=ON \
  -DHS_SANITIZE=thread \
  -DHS_BUILD_TESTS=ON
cmake --build build/check/tsan -j "$JOBS"
TSAN_LAUNCHER=()
if command -v setarch >/dev/null 2>&1 && setarch "$(uname -m)" -R true >/dev/null 2>&1; then
  TSAN_LAUNCHER=(setarch "$(uname -m)" -R)
fi
TSAN_OPTIONS=halt_on_error=1:second_deadlock_stack=1 \
  "${TSAN_LAUNCHER[@]+"${TSAN_LAUNCHER[@]}"}" \
  ctest --test-dir build/check/tsan --output-on-failure --no-tests=error --timeout 300

echo ""
echo "[4/5] Clang++ + Werror -> build/check/clang"
cmake -S . -B build/check/clang -G Ninja \
  -DCMAKE_CXX_COMPILER=clang++ \
  -DCMAKE_BUILD_TYPE=Debug \
  -DHS_WERROR=ON \
  -DHS_BUILD_TESTS=ON
cmake --build build/check/clang -j "$JOBS"
ctest --test-dir build/check/clang --output-on-failure --no-tests=error --timeout 180

echo ""
echo "[5/5] Release + Werror + E2E -> build/check/release"
cmake -S . -B build/check/release -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DHS_WERROR=ON \
  -DHS_BUILD_TESTS=ON
cmake --build build/check/release -j "$JOBS"
ctest --test-dir build/check/release --output-on-failure --no-tests=error --timeout 180
ctest --test-dir build/check/release -L e2e --output-on-failure --no-tests=error --timeout 120

echo ""
echo "============================================================"
echo "ALL 5 CONFIGURATIONS PASSED:"
echo "  1. build/check/debug   (GCC Debug + Werror)"
echo "  2. build/check/asan    (GCC ASan + UBSan)"
echo "  3. build/check/tsan    (GCC TSan)"
echo "  4. build/check/clang   (Clang++ Debug + Werror)"
echo "  5. build/check/release (GCC Release + Werror + E2E)"
echo "============================================================"
