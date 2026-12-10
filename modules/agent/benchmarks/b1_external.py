#!/usr/bin/env python3
"""G7 benchmark: external NDJSON bridge round-trip on localhost.

Measures tools/list (schema serialization) and agent/snapshot (dispatcher +
snapshot assembly) over a real TCP socket to a headless editor. Results are
written to benchmarks/latest.json for before/after comparisons. Standard library
only; not part of CI because it needs a built engine binary.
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
            sock.settimeout(10.0)
            return sock
        except OSError as exc:  # noqa: PERF203 - retry loop
            last = exc
            time.sleep(0.2)
    raise RuntimeError(f"cannot connect: {last}")


def _call(file, request_id: int, method: str, params: dict) -> dict:
    payload = {"jsonrpc": "2.0", "id": request_id, "method": method, "params": params}
    file.write((json.dumps(payload) + "\n").encode("utf-8"))
    file.flush()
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


def run(exe: Path, out: Path, calls: int, timeout: float) -> int:
    port = _free_port()
    tmp = Path(tempfile.mkdtemp(prefix="g7-bench-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project)
    log_path = tmp / "engine.log"
    log = log_path.open("w", encoding="utf-8")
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
        _call(file, 1, "initialize", {"token": TOKEN})
        list_samples: list[float] = []
        snap_samples: list[float] = []
        snap_dedupe_samples: list[float] = []
        read_samples: list[float] = []
        for i in range(calls):
            started = time.perf_counter_ns()
            reply = _call(file, 1000 + i, "tools/list", {})
            list_samples.append((time.perf_counter_ns() - started) / 1000.0)
            assert "result" in reply, reply
        for i in range(max(1, calls // 2)):
            started = time.perf_counter_ns()
            reply = _call(file, 2000 + i, "agent/snapshot", {})
            snap_samples.append((time.perf_counter_ns() - started) / 1000.0)
            assert reply["result"]["call_count"] >= 0, reply
        for i in range(max(1, calls // 4)):
            started = time.perf_counter_ns()
            reply = _call(file, 2500 + i, "agent/snapshot", {"dedupe": True})
            snap_dedupe_samples.append((time.perf_counter_ns() - started) / 1000.0)
            assert reply["result"]["deduped"] is True, reply
            assert "capabilities" not in reply["result"], reply
        for i in range(max(1, calls // 4)):
            started = time.perf_counter_ns()
            reply = _call(
                file,
                3000 + i,
                "tools/call",
                {"name": "workspace.read", "arguments": {"path": "project.godot"}},
            )
            read_samples.append((time.perf_counter_ns() - started) / 1000.0)
            assert reply["result"]["isError"] is False, reply

        result = {
            "engine": str(exe),
            "transport": "ndjson-jsonrpc-tcp-127.0.0.1",
            "tools_list": _summary(list_samples),
            "agent_snapshot": _summary(snap_samples),
            "agent_snapshot_dedupe": _summary(snap_dedupe_samples),
            "workspace_read": _summary(read_samples),
            "at": time.strftime("%Y-%m-%dT%H:%M:%S%z"),
        }
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
        print(json.dumps(result, indent=2))
        budget = 100_000.0
        if result["tools_list"]["p95_us"] > budget or result["agent_snapshot"]["p95_us"] > budget:
            print(f"G7_BENCH=FAIL p95 over {budget} us", file=sys.stderr)
            return 1
        print("G7_BENCH=PASS")
        return 0
    finally:
        if sock is not None:
            sock.close()
        proc.terminate()
        try:
            proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            subprocess.run(["taskkill", "/PID", str(proc.pid), "/T", "/F"], capture_output=True)
        log.close()
        shutil.rmtree(tmp, ignore_errors=True)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--out", type=Path, default=ROOT / "benchmarks" / "latest.json")
    parser.add_argument("--calls", type=int, default=100)
    parser.add_argument("--timeout", type=float, default=120.0)
    args = parser.parse_args()
    if not args.exe.exists():
        print(f"G7_BENCH=SKIP missing {args.exe}", file=sys.stderr)
        return 2
    return run(args.exe, args.out, args.calls, args.timeout)


if __name__ == "__main__":
    sys.exit(main())
