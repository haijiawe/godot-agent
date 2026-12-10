#!/usr/bin/env python3
"""G81 tools/batch benchmark: amortize read-only tool calls into one RPC."""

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
TOKEN = "bench-batch-token"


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


def _write(file, payload: dict) -> None:
    file.write((json.dumps(payload) + "\n").encode("utf-8"))
    file.flush()


def _read(file) -> dict:
    line = file.readline()
    if not line:
        raise RuntimeError("bridge closed")
    return json.loads(line.decode("utf-8"))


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
    tmp = Path(tempfile.mkdtemp(prefix="g81-batch-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project)
    log = (tmp / "engine.log").open("w", encoding="utf-8")
    proc = subprocess.Popen(
        [
            str(exe), "--editor", "--headless", "--path", str(project),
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
        _write(file, {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"token": TOKEN}})
        _read(file)

        calls = [
            {"id": f"r{i}", "name": "workspace.read", "arguments": {"path": "project.godot"}}
            for i in range(count)
        ]
        for _ in range(3):
            _write(file, {"jsonrpc": "2.0", "id": 2, "method": "tools/batch", "params": {"calls": calls}})
            reply = _read(file)
            assert reply["result"]["count"] == count, reply

        batch_samples: list[float] = []
        per_call: list[float] = []
        for b in range(batches):
            started = time.perf_counter_ns()
            _write(file, {"jsonrpc": "2.0", "id": 100 + b, "method": "tools/batch", "params": {"calls": calls}})
            reply = _read(file)
            elapsed = (time.perf_counter_ns() - started) / 1000.0
            assert reply["result"]["count"] == count, reply
            assert all(item["result"]["isError"] is False for item in reply["result"]["results"]), reply
            batch_samples.append(elapsed)
            per_call.append(elapsed / count)

        result = {
            "exe": str(exe),
            "batch_size": count,
            "batches": batches,
            "batch_total_us": _summary(batch_samples),
            "per_call_us": _summary(per_call),
            "calls_per_second_p50": round(1_000_000.0 / statistics.median(per_call), 1),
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
    parser.add_argument("--out", type=Path, default=ROOT / "benchmarks" / "g81-batch.json")
    parser.add_argument("--count", type=int, default=20)
    parser.add_argument("--batches", type=int, default=20)
    parser.add_argument("--timeout", type=float, default=30.0)
    args = parser.parse_args()
    return run(args.exe, args.out, args.count, args.batches, args.timeout)


if __name__ == "__main__":
    sys.exit(main())
