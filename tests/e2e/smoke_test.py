#!/usr/bin/env python3
"""End-to-end binary smoke test for http_server (Python 3 stdlib only)."""

import argparse
import http.client
import json
import os
import re
import selectors
import signal
import socket
import subprocess
import sys
import time


def read_line_with_timeout(fd: int, timeout_sec: float) -> str:
    """Read a single LF-terminated line from a pipe fd with a hard deadline."""
    sel = selectors.DefaultSelector()
    sel.register(fd, selectors.EVENT_READ)
    buf = bytearray()
    deadline = time.monotonic() + timeout_sec
    try:
        while True:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise TimeoutError(f"Timed out after {timeout_sec}s waiting for readiness line")
            events = sel.select(timeout=min(remaining, 0.2))
            if not events:
                continue
            chunk = os.read(fd, 1)
            if not chunk:
                break
            if chunk == b"\n":
                break
            buf.extend(chunk)
    finally:
        sel.close()
    return buf.decode("utf-8", errors="replace").strip()


def check_cli_flags(binary: str) -> None:
    r_unknown = subprocess.run(
        [binary, "--unknown-flag"], capture_output=True, text=True, timeout=10
    )
    assert r_unknown.returncode == 2, (r_unknown.returncode, r_unknown.stdout, r_unknown.stderr)
    assert "Usage:" in r_unknown.stderr, r_unknown.stderr

    r_port = subprocess.run(
        [binary, "--port", "99999"], capture_output=True, text=True, timeout=10
    )
    assert r_port.returncode == 2, (r_port.returncode, r_port.stdout, r_port.stderr)
    assert "Usage:" in r_port.stderr, r_port.stderr

    r_help = subprocess.run([binary, "--help"], capture_output=True, text=True, timeout=10)
    assert r_help.returncode == 0, (r_help.returncode, r_help.stdout, r_help.stderr)
    assert "--port" in r_help.stdout and "--host" in r_help.stdout, r_help.stdout


def check_eaddrinuse(binary: str) -> None:
    sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    try:
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        sock.bind(("127.0.0.1", 0))
        sock.listen(5)
        occupied_port = sock.getsockname()[1]

        res = subprocess.run(
            [binary, "--host", "127.0.0.1", "--port", str(occupied_port)],
            capture_output=True,
            text=True,
            timeout=10,
        )
        assert res.returncode == 1, (res.returncode, res.stdout, res.stderr)
    finally:
        sock.close()


def check_live_server(binary: str) -> None:
    proc = subprocess.Popen(
        [binary, "--host", "127.0.0.1", "--port", "0"],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    try:
        assert proc.stdout is not None and proc.stderr is not None
        banner = read_line_with_timeout(proc.stdout.fileno(), 10.0)
        if not banner:
            rc = proc.poll()
            err = proc.stderr.read().decode("utf-8", errors="replace")
            raise AssertionError(f"Server exited early (rc={rc}) without banner. stderr:\n{err}")

        match = re.match(r"^listening on http://([^:\s]+):(\d+)$", banner)
        assert match is not None, f"Unexpected readiness banner: {banner!r}"
        host = match.group(1)
        port = int(match.group(2))
        assert port > 0, f"Expected positive ephemeral port, got {port}"

        conn = http.client.HTTPConnection(host, port, timeout=5)
        try:
            # 1. GET /
            conn.request("GET", "/")
            r1 = conn.getresponse()
            body1 = r1.read()
            assert r1.status == 200, (r1.status, body1)
            assert body1 == b"Hello from hs\n", body1
            assert r1.getheader("Date") is not None, "Missing Date header"
            assert r1.getheader("Server") is not None, "Missing Server header"
            assert conn.sock is not None
            client_addr = conn.sock.getsockname()

            # 2. GET /health on the SAME TCP connection (keep-alive proof)
            conn.request("GET", "/health")
            r2 = conn.getresponse()
            body2 = r2.read()
            assert r2.status == 200, (r2.status, body2)
            assert body2 == b"ok\n", body2
            assert conn.sock is not None and conn.sock.getsockname() == client_addr, (
                "Expected keep-alive socket reuse",
                conn.sock.getsockname() if conn.sock else None,
                client_addr,
            )

            # 3. POST /echo preserving Content-Type and body
            payload = b"smoke-payload"
            conn.request("POST", "/echo", body=payload, headers={"Content-Type": "application/json"})
            r3 = conn.getresponse()
            body3 = r3.read()
            assert r3.status == 200, (r3.status, body3)
            assert body3 == payload, body3
            assert r3.getheader("Content-Type") == "application/json", r3.getheader("Content-Type")
            assert conn.sock is not None and conn.sock.getsockname() == client_addr

            # 4. GET /hello/alice (path parameter)
            conn.request("GET", "/hello/alice")
            r4 = conn.getresponse()
            body4 = r4.read()
            assert r4.status == 200, (r4.status, body4)
            assert body4 == b"Hello, alice!\n", body4
            assert conn.sock is not None and conn.sock.getsockname() == client_addr

            # 5. HEAD / (Content-Length matches GET, empty body)
            conn.request("HEAD", "/")
            r5 = conn.getresponse()
            body5 = r5.read()
            assert r5.status == 200, (r5.status, body5)
            assert body5 == b"", body5
            assert r5.getheader("Content-Length") == str(len(b"Hello from hs\n")), r5.getheader(
                "Content-Length"
            )

            # 6. GET /nonexistent -> 404
            conn.request("GET", "/nonexistent")
            r6 = conn.getresponse()
            _ = r6.read()
            assert r6.status == 404, r6.status

            # 7. DELETE /health -> 405 with Allow containing GET and HEAD
            conn.request("DELETE", "/health")
            r7 = conn.getresponse()
            _ = r7.read()
            assert r7.status == 405, r7.status
            allow = r7.getheader("Allow") or ""
            assert "GET" in allow and "HEAD" in allow, allow

            # 8. GET /demo -> 200 HTML demo page
            conn.request("GET", "/demo")
            r8 = conn.getresponse()
            body8 = r8.read().decode("utf-8", errors="replace")
            assert r8.status == 200, (r8.status, body8[:200])
            ct8 = r8.getheader("Content-Type") or ""
            assert ct8.startswith("text/html"), ct8
            assert "C++20" in body8, "Expected 'C++20' in /demo HTML body"

            # 9. GET /info -> 200 JSON server metadata
            conn.request("GET", "/info")
            r9 = conn.getresponse()
            body9 = r9.read().decode("utf-8", errors="replace")
            assert r9.status == 200, (r9.status, body9)
            ct9 = r9.getheader("Content-Type") or ""
            assert ct9.startswith("application/json"), ct9
            info = json.loads(body9)
            assert info["name"] == "hs", info
            assert info["version"] == "0.1.0", info
            assert info["port"] == port, (info["port"], port)
            assert info["active_connections"] >= 1, info
            endpoints = info["endpoints"]
            assert any("/demo" in e for e in endpoints), endpoints
            assert "GET /demo" in endpoints, endpoints
            assert "GET /info" in endpoints, endpoints
        finally:
            conn.close()

        proc.send_signal(signal.SIGTERM)
        rc = proc.wait(timeout=10)
        assert rc == 0, f"Expected exit code 0 after SIGTERM, got {rc}"
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait(timeout=5)
        if proc.stdout:
            proc.stdout.close()
        if proc.stderr:
            proc.stderr.close()


def main() -> int:
    parser = argparse.ArgumentParser(description="E2E smoke test for http_server")
    parser.add_argument("--binary", required=True, help="Path to compiled http_server executable")
    args = parser.parse_args()

    if not os.path.isfile(args.binary) or not os.access(args.binary, os.X_OK):
        print(f"Binary not found or not executable: {args.binary}", file=sys.stderr)
        return 1

    check_cli_flags(args.binary)
    check_eaddrinuse(args.binary)
    check_live_server(args.binary)
    print(f"PASS smoke_test ({args.binary})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
