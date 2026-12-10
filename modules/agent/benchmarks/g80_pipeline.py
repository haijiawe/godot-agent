#!/usr/bin/env python3
"""G80 pipeline benchmark: send N NDJSON requests before reading replies.

This measures throughput when a client pipelines idempotent read-only requests
instead of waiting for each reply (the b1_external.py pattern). Single-request
latency is still bounded by the editor frame; this script answers whether the
bridge can amortize that frame over a batch.

Standard library only; needs a built engine binary like b1_external.py.
"""

from __future__ import annotations

import argparse
import json
import shutil
import socket
import statistics
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g7-project"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")
TOKEN = "bench-token"


def _free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
        sock.bind(("127.0.0.1", 0))
        return int(sock.getsockname()[1])


def _connect(port: int, timeout: float = 30.0) -> socket.socket:
    deadline = time.time() + timeout
    last: Exception | None = None
    while time.time() < deadline:
        try:
            sock = socket.create_connection(("127.0.0.1", port), timeout=2.0)
            sock.settimeout(30.0)
            return sock
        except OSError as exc:  # noqa: PERF203 - retry loop
            last = exc
            time.sleep(0.2)
    raise RuntimeError(f"cannot connect: {last}")


def _line(request_id: int, method: str, params: dict) -> bytes:
    payload = {"jsonrpc": "2.0", "id": request_id, "method": method, "params": params}
    return (json.dumps(payload) + "\n").encode("utf-8")


def _read_reply(file) -> dict:
    line = file.readline()
    if not line:
        raise RuntimeError("bridge closed")
    return json.loads(line.decode("utf-8"))


def _batch(file, start_id: int, count: int, method: str, params: dict) -> tuple[float, list[dict]]:
    blob = b"".join(_line(start_id + i, method, params) for i in range(count))
    started = time.perf_counter_ns()
    file.write(blob)
    file.flush()
    replies = [_read_reply(file) for _ in range(count)]
    return (time.perf_counter_ns() - started) / 1000.0, replies


def _summary(samples: list[float]) -> dict:
    ordered = sorted(samples)
    return {
        "count": len(ordered),
        "p50_us": round(statistics.median(ordered), 1),
        "p95_us": round(ordered[max(0, int(len(ordered) * 0.95) - 1)], 1),
        "max_us": round(ordered[-1], 1),
    }


def run(exe: Path, out: Path, count: int, batches: int, timeout: float) -> int:
    port = _free_port()
    tmp = Path(tempfile.mkdtemp(prefix="g80-pipeline-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project)
    log = (tmp / "engine.log").open("w", encoding="utf-8")
    proc = subprocess.Popen(
        [
            str(exe),
            "--editor",
            "--headless",
            "--path",
            str(project),
            "--agent-allow-danger",
            f"--agent-external-port={port}",
            f"--agent-external-token={TOKEN}",
        ],
        cwd=project,
        stdout=log,
        stderr=subprocess.STDOUT,
        text=True,
    )
    sock: socket.socket | None = None
    try:
        sock = _connect(port)
        file = sock.makefile("rwb")
        init = _line(1, "initialize", {"token": TOKEN})
        file.write(init)
        file.flush()
        _read_reply(file)

        for i in range(3):
            _, replies = _batch(file, 100 + i * count, count, "tools/list", {})
            assert all("result" in reply for reply in replies), replies

        batch_samples: list[float] = []
        per_request: list[float] = []
        for b in range(batches):
            elapsed, replies = _batch(file, 10000 + b * count, count, "tools/list", {})
            assert all("result" in reply for reply in replies), replies
            batch_samples.append(elapsed)
            per_request.append(elapsed / count)

        average_batch = sum(batch_samples) / len(batch_samples)
        median_batch = statistics.median(batch_samples)
        result = {
            "exe": str(exe),
            "batch_size": count,
            "batches": batches,
            "batch_total_us": _summary(batch_samples),
            "per_request_us": _summary(per_request),
            "throughput_rps_avg": round(1_000_000.0 / average_batch * count, 1),
            "throughput_rps_p50": round(1_000_000.0 / median_batch * count, 1),
        }
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
        print(json.dumps(result, indent=2))
        return 0
    finally:
        if sock is not None:
            sock.close()
        proc.terminate()
        try:
            proc.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait(timeout=timeout)
        log.close()


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--out", type=Path, default=ROOT / "benchmarks" / "g80-pipeline.json")
    parser.add_argument("--count", type=int, default=20, help="requests per batch")
    parser.add_argument("--batches", type=int, default=20)
    parser.add_argument("--timeout", type=float, default=30.0)
    args = parser.parse_args()
    return run(args.exe, args.out, args.count, args.batches, args.timeout)


if __name__ == "__main__":
    sys.exit(main())
