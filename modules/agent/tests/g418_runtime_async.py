#!/usr/bin/env python3
"""G418 (S0 skeleton): runtime-wait / runtime-request metrics baseline.

S0 times `RuntimeManager::_request` and `RuntimeManager::wait` inside
`agent/metrics`. S1 moves the blocking request/wait loop off the main-thread
poll (RuntimeIoThread + wait state machine). This probe pins the contract and
records the baseline: a no-run `runtime.wait` still records `runtime_wait_ms`,
`agent/metrics` stays cheap after that call, and the snapshot shape holds.

Run: python tests/g418_runtime_async.py --exe <editor console exe> [--keep]
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")
TOKEN = "g418-runtime-async-token"
PROJECT_NAME = "g418-runtime-async"

PROJECT_GODOT = """; Engine configuration file.
config_version=5

[application]

config/name="g418-runtime-async"
config/features=PackedStringArray("4.8")
"""

STAT_KEYS = ("count", "total_ms", "min_ms", "max_ms", "mean_ms", "p50_ms", "p95_ms", "p99_ms", "last_ms", "samples")


def _free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
        sock.bind(("127.0.0.1", 0))
        return int(sock.getsockname()[1])


class Client:
    def __init__(self, sock: socket.socket) -> None:
        self.sock = sock
        self.file = sock.makefile("rwb")
        self.next_id = 1

    def call(self, method: str, params: dict | None = None, timeout: float = 60.0) -> dict:
        self.sock.settimeout(timeout)
        request: dict = {"jsonrpc": "2.0", "method": method, "id": self.next_id}
        self.next_id += 1
        if params is not None:
            request["params"] = params
        self.file.write((json.dumps(request, ensure_ascii=False) + "\n").encode("utf-8"))
        self.file.flush()
        line = self.file.readline()
        if not line:
            raise RuntimeError("bridge closed the connection")
        return json.loads(line.decode("utf-8"))

    def tool(self, name: str, arguments: dict) -> dict:
        reply = self.call("tools/call", {"name": name, "arguments": arguments})
        if "error" in reply:
            raise RuntimeError(f"bridge error: {reply['error']}")
        return reply.get("result", {}).get("structuredContent", {})

    def close(self) -> None:
        try:
            self.file.close()
        finally:
            self.sock.close()


def _boot(exe: Path, project: Path, log_path: Path, timeout: float) -> tuple[subprocess.Popen, Client]:
    port = _free_port()
    log = log_path.open("w", encoding="utf-8")
    env = dict(os.environ)
    env["AGENT_PERF_TRACE"] = "1"
    proc = subprocess.Popen(
        [
            str(exe),
            "--editor",
            "--headless",
            "--path",
            str(project),
            f"--agent-external-port={port}",
            f"--agent-external-token={TOKEN}",
            "--agent-full",
        ],
        cwd=project,
        stdout=log,
        stderr=subprocess.STDOUT,
        text=True,
        env=env,
    )
    deadline = time.time() + timeout
    while time.time() < deadline:
        if proc.poll() is not None:
            raise RuntimeError(log_path.read_text(encoding="utf-8", errors="replace")[-4000:])
        if "AGENT_EXTERNAL_LISTENING" in log_path.read_text(encoding="utf-8", errors="replace"):
            break
        time.sleep(0.15)
    else:
        raise RuntimeError("external bridge did not start")
    sock = socket.create_connection(("127.0.0.1", port), timeout=5.0)
    client = Client(sock)
    client.call("initialize", {"protocolVersion": "2025-06-18", "token": TOKEN})
    return proc, client


def _row_well_formed(row: dict) -> bool:
    if not isinstance(row, dict) or any(key not in row for key in STAT_KEYS):
        return False
    try:
        return (
            int(row["count"]) > 0
            and float(row["min_ms"]) <= float(row["p50_ms"]) <= float(row["max_ms"])
            and int(row["samples"]) > 0
        )
    except (TypeError, ValueError):
        return False


def run(exe: Path, keep: bool, timeout: float) -> int:
    tmp = Path(tempfile.mkdtemp(prefix="g418-runtime-async-"))
    project = tmp / "project"
    project.mkdir(parents=True)
    (project / "project.godot").write_text(PROJECT_GODOT, encoding="utf-8", newline="\n")

    appdata = os.environ.get("APPDATA")
    user_dir = Path(appdata) / "Godot" / "app_userdata" / PROJECT_NAME if appdata else None
    if user_dir is not None:
        shutil.rmtree(user_dir, ignore_errors=True)

    checks: list[tuple[str, bool, str]] = []

    def check(name: str, condition: bool, detail: object = "") -> None:
        checks.append((name, bool(condition), str(detail)))

    log = tmp / "g418.log"
    proc, client = _boot(exe, project, log, timeout)
    try:
        before = client.call("agent/metrics", {}).get("result", {})
        check("metrics ok before", before.get("ok") is True, before.get("ok"))
        check(
            "no runtime_wait before any run",
            "runtime_wait_ms" not in before.get("metrics", {}),
            sorted(before.get("metrics", {}).keys()),
        )

        # No runtime is running: wait() must fail fast with precondition_failed,
        # yet still account one runtime_wait_ms sample through the RAII timer.
        call_started = time.perf_counter()
        wait_reply = client.tool("runtime.wait", {"run_id": ""})
        wait_call_ms = (time.perf_counter() - call_started) * 1000.0
        check(
            "runtime.wait without run_id fails fast",
            wait_reply.get("ok") is False and wait_reply.get("code") == "precondition_failed",
            wait_reply,
        )
        check("no-run wait returns quickly", wait_call_ms < 2000.0, f"{wait_call_ms:.2f} ms")

        # A2: resumable waits. An unknown wait_id is rejected as not_found, and an
        # idle manager reports zero live wait jobs through the metrics gauge.
        unknown_reply = client.tool("runtime.wait", {"wait_id": "wait_does_not_exist"})
        check(
            "unknown wait_id is rejected",
            unknown_reply.get("ok") is False and unknown_reply.get("code") == "not_found",
            unknown_reply,
        )

        started = time.perf_counter()
        after = client.call("agent/metrics", {}).get("result", {})
        metrics_call_ms = (time.perf_counter() - started) * 1000.0
        row = after.get("metrics", {}).get("runtime_wait_ms", {})
        check("metrics ok after", after.get("ok") is True, after.get("ok"))
        check("runtime_wait timed", _row_well_formed(row), row)
        check("runtime_wait counted twice", int(row.get("count", 0)) >= 2, row.get("count"))
        check(
            "runtime_request untouched without a run",
            "runtime_request_ms" not in after.get("metrics", {}),
            sorted(after.get("metrics", {}).keys()),
        )
        check("metrics call stays cheap", metrics_call_ms < 1000.0, f"{metrics_call_ms:.2f} ms")
        check(
            "gauges and counters present",
            isinstance(after.get("counters"), dict) and isinstance(after.get("gauges"), dict),
            list(after.keys()),
        )
        check(
            "no wait job stays registered",
            after.get("gauges", {}).get("runtime_wait_jobs") == 0,
            after.get("gauges", {}).get("runtime_wait_jobs"),
        )

        baseline = {
            "metrics_call_ms": round(metrics_call_ms, 3),
            "no_run_wait_call_ms": round(wait_call_ms, 3),
            "runtime_wait_p50_ms": row.get("p50_ms"),
        }
        print("G418_BASELINE=" + json.dumps(baseline, sort_keys=True))
    finally:
        client.close()
        if proc.poll() is None:
            if os.name == "nt":
                subprocess.run(["taskkill", "/T", "/F", "/PID", str(proc.pid)], capture_output=True, text=True)
            else:
                proc.kill()
            try:
                proc.wait(timeout=20)
            except subprocess.TimeoutExpired:
                proc.kill()

    failed = 0
    for name, ok, detail in checks:
        if ok:
            print("G418_PASS=", name)
        else:
            failed += 1
            print("G418_FAIL=", name, " ", detail[:400])
    print(f"G418_TOTAL={len(checks)} G418_FAILED={failed}")
    if failed == 0 and not keep:
        shutil.rmtree(tmp, ignore_errors=True)
        if user_dir is not None:
            shutil.rmtree(user_dir, ignore_errors=True)
    else:
        print(f"G418_PROJECT={project}")
    return 1 if failed else 0


def main() -> int:
    parser = argparse.ArgumentParser(description="G418 runtime async metrics baseline")
    parser.add_argument("--exe", default=str(DEFAULT_EXE))
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=240.0)
    args = parser.parse_args()
    return run(Path(args.exe), args.keep, args.timeout)


if __name__ == "__main__":
    sys.exit(main())
