#!/usr/bin/env bash
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$REPO_ROOT"

IMAGE="${IMAGE:-multithreaded-http-server-cpp:local}"
PORT="${PORT:-18080}"
NAME="${NAME:-hs-docker-smoke}"

trap 'docker rm -f "$NAME" >/dev/null 2>&1 || true' EXIT

docker rm -f "$NAME" >/dev/null 2>&1 || true
docker build -t "$IMAGE" .
docker run -d --name "$NAME" -p "127.0.0.1:${PORT}:8080" "$IMAGE" >/dev/null

READY=0
for _ in $(seq 1 100); do
  if curl -fsS "http://127.0.0.1:${PORT}/health" >/dev/null 2>&1; then
    READY=1
    break
  fi
  sleep 0.1
done

if [[ "$READY" -ne 1 ]]; then
  echo "ERROR: container did not become ready on 127.0.0.1:${PORT}" >&2
  docker logs "$NAME" >&2 || true
  exit 1
fi

assert_eq() {
  local label="$1"
  local actual="$2"
  local expected="$3"
  if [[ "$actual" != "$expected" ]]; then
    echo "FAIL [$label]: expected '$expected', got '$actual'" >&2
    docker logs "$NAME" >&2 || true
    exit 1
  fi
}

HEALTH="$(curl -fsS "http://127.0.0.1:${PORT}/health" | tr -d '\r\n')"
assert_eq "GET /health" "$HEALTH" "ok"

ROOT="$(curl -fsS "http://127.0.0.1:${PORT}/" | tr -d '\r\n')"
assert_eq "GET /" "$ROOT" "Hello from hs"

ECHO="$(curl -fsS -X POST -H "Content-Type: text/plain" --data "ping" "http://127.0.0.1:${PORT}/echo")"
assert_eq "POST /echo" "$ECHO" "ping"

HELLO="$(curl -fsS "http://127.0.0.1:${PORT}/hello/Obama" | tr -d '\r\n')"
assert_eq "GET /hello/Obama" "$HELLO" "Hello, Obama!"

STATUS_404="$(curl -sS -o /dev/null -w '%{http_code}' "http://127.0.0.1:${PORT}/nope")"
assert_eq "GET /nope status" "$STATUS_404" "404"

STATUS_405="$(curl -sS -o /dev/null -w '%{http_code}' -X DELETE "http://127.0.0.1:${PORT}/")"
assert_eq "DELETE / status" "$STATUS_405" "405"

DEMO_TMP="$(mktemp)"
DEMO_STATUS="$(curl -sS -o "$DEMO_TMP" -w '%{http_code}' "http://127.0.0.1:${PORT}/demo")"
assert_eq "GET /demo status" "$DEMO_STATUS" "200"
if ! grep -q "C++20" "$DEMO_TMP"; then
  echo "FAIL [GET /demo]: expected body to contain 'C++20'" >&2
  rm -f "$DEMO_TMP"
  docker logs "$NAME" >&2 || true
  exit 1
fi
rm -f "$DEMO_TMP"

INFO_TMP="$(mktemp)"
INFO_STATUS="$(curl -sS -o "$INFO_TMP" -w '%{http_code}' "http://127.0.0.1:${PORT}/info")"
assert_eq "GET /info status" "$INFO_STATUS" "200"
python3 - "$INFO_TMP" <<'PY'
import json
import sys
with open(sys.argv[1], "r", encoding="utf-8") as fh:
    data = json.load(fh)
assert "version" in data and data["version"] == "0.1.0", data
assert data.get("name") == "hs", data
assert "GET /demo" in data.get("endpoints", []), data
assert "GET /info" in data.get("endpoints", []), data
PY
rm -f "$INFO_TMP"

docker stop -t 10 "$NAME" >/dev/null
EXIT_CODE="$(docker inspect --format '{{.State.ExitCode}}' "$NAME")"
assert_eq "container graceful exit code" "$EXIT_CODE" "0"

echo "docker smoke: PASS"
