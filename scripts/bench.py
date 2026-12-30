#!/usr/bin/env python3
"""Zero-dependency HTTP/1.1 keep-alive benchmark client for hs (Python 3 stdlib only).

Note: Because this tool uses Python's http.client across threads (subject to Python
interpreter and GIL overhead), true C++ server capacity is higher than the numbers
reported here. For higher-fidelity load testing, use a native load generator such as
wrk (e.g., `wrk -t4 -c32 -d10s http://127.0.0.1:8080/health`).
"""

import argparse
from collections import Counter
import http.client
import math
import statistics
import sys
import threading
import time
from urllib.parse import urlsplit


def percentile(sorted_values: list[float], pct: float) -> float:
    if not sorted_values:
        return 0.0
    if len(sorted_values) == 1:
        return sorted_values[0]
    rank = (pct / 100.0) * (len(sorted_values) - 1)
    lo = math.floor(rank)
    hi = math.ceil(rank)
    if lo == hi:
        return sorted_values[lo]
    frac = rank - lo
    return sorted_values[lo] + (sorted_values[hi] - sorted_values[lo]) * frac


def parse_http_url(url: str) -> tuple[str, int, str]:
    parts = urlsplit(url)
    if parts.scheme != "http" or not parts.hostname:
        raise ValueError(f"Unsupported URL (expected http://host[:port]/path): {url!r}")
    host = parts.hostname
    port = parts.port if parts.port is not None else 80
    path = parts.path or "/"
    if parts.query:
        path = f"{path}?{parts.query}"
    return host, port, path


def run_warmup(host: str, port: int, path: str, count: int) -> None:
    if count <= 0:
        return
    conn = http.client.HTTPConnection(host, port, timeout=15)
    try:
        for _ in range(count):
            try:
                conn.request("GET", path)
                resp = conn.getresponse()
                resp.read()
            except Exception:
                conn.close()
                conn = http.client.HTTPConnection(host, port, timeout=15)
                conn.request("GET", path)
                resp = conn.getresponse()
                resp.read()
    finally:
        conn.close()


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Lightweight Python stdlib HTTP/1.1 keep-alive benchmark for hs."
    )
    parser.add_argument(
        "--url",
        default="http://127.0.0.1:8080/health",
        help="Target HTTP URL (default: http://127.0.0.1:8080/health)",
    )
    parser.add_argument(
        "--connections",
        type=int,
        default=32,
        help="Number of concurrent worker connections (default: 32)",
    )
    parser.add_argument(
        "--requests",
        type=int,
        default=2000,
        help="Total requests distributed across all connections (default: 2000)",
    )
    parser.add_argument(
        "--warmup",
        type=int,
        default=50,
        help="Sequential warmup requests before timing (default: 50)",
    )
    args = parser.parse_args()

    if args.connections < 1:
        print("ERROR: --connections must be >= 1", file=sys.stderr)
        return 2
    if args.requests < 1:
        print("ERROR: --requests must be >= 1", file=sys.stderr)
        return 2
    if args.warmup < 0:
        print("ERROR: --warmup must be >= 0", file=sys.stderr)
        return 2

    try:
        host, port, path = parse_http_url(args.url)
    except ValueError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 2

    try:
        run_warmup(host, port, path, args.warmup)
    except Exception as exc:
        print(f"ERROR: warmup failed against {args.url}: {exc}", file=sys.stderr)
        return 1

    lock = threading.Lock()
    latencies_ms: list[float] = []
    status_counts: Counter[int] = Counter()
    errors: list[str] = []

    barrier = threading.Barrier(args.connections)
    base_reqs, rem_reqs = divmod(args.requests, args.connections)

    start_times: list[float] = []

    def worker(worker_idx: int, num_requests: int) -> None:
        local_latencies: list[float] = []
        local_statuses: Counter[int] = Counter()
        local_errors: list[str] = []

        conn = http.client.HTTPConnection(host, port, timeout=30)
        try:
            idx = barrier.wait()
            if idx == 0:
                start_times.append(time.perf_counter())
            for _ in range(num_requests):
                t0 = time.perf_counter()
                try:
                    conn.request("GET", path)
                    resp = conn.getresponse()
                    resp.read()
                    elapsed_ms = (time.perf_counter() - t0) * 1000.0
                    local_latencies.append(elapsed_ms)
                    local_statuses[resp.status] += 1
                except Exception as exc:
                    local_errors.append(f"worker {worker_idx}: {type(exc).__name__}: {exc}")
                    try:
                        conn.close()
                    except Exception:
                        pass
                    conn = http.client.HTTPConnection(host, port, timeout=30)
        finally:
            try:
                conn.close()
            except Exception:
                pass

        with lock:
            latencies_ms.extend(local_latencies)
            status_counts.update(local_statuses)
            errors.extend(local_errors)

    threads = []
    for i in range(args.connections):
        count = base_reqs + (1 if i < rem_reqs else 0)
        t = threading.Thread(target=worker, args=(i, count))
        threads.append(t)

    t_fallback_start = time.perf_counter()
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    t_end = time.perf_counter()

    t_start = start_times[0] if start_times else t_fallback_start
    elapsed_sec = max(t_end - t_start, 1e-9)

    success_count = sum(status_counts.values())
    error_count = len(errors)
    throughput = success_count / elapsed_sec

    latencies_ms.sort()
    p50 = percentile(latencies_ms, 50.0)
    p95 = percentile(latencies_ms, 95.0)
    p99 = percentile(latencies_ms, 99.0)
    mean_ms = statistics.fmean(latencies_ms) if latencies_ms else 0.0
    max_ms = latencies_ms[-1] if latencies_ms else 0.0

    status_str = ", ".join(f"{code}: {cnt}" for code, cnt in sorted(status_counts.items())) or "none"

    print("=== hs benchmark summary ===")
    print(f"Target URL:   {args.url}")
    print(f"Connections:  {args.connections}")
    print(f"Requests:     {args.requests} (warmup: {args.warmup})")
    print(f"Elapsed:      {elapsed_sec:.3f} s")
    print(f"Throughput:   {throughput:.1f} req/s")
    print(f"Succeeded:    {success_count}")
    print(f"Errors:       {error_count}")
    print(f"Statuses:     {status_str}")
    print(
        f"Latency (ms): p50={p50:.3f}  p95={p95:.3f}  p99={p99:.3f}  "
        f"mean={mean_ms:.3f}  max={max_ms:.3f}"
    )

    if error_count > 0:
        print("Sample errors:", file=sys.stderr)
        for sample in errors[:5]:
            print(f"  - {sample}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
