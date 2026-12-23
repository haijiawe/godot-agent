#!/usr/bin/env python3
"""G417 (S0 skeleton): view-projection metrics baseline.

S0 adds `agent/metrics` (core/agent_metrics.*) and times the projection path
that the dock hits every refresh: `AgentHost::ui_state()` -> `llm_state()` ->
`resources()` / `llm_cards()`. S1 makes that path cheap (revision gate +
cached projection + incremental resources). This probe only pins the contract
and records the baseline numbers the S1 change must beat:

  * `agent/metrics` answers with ok/metrics/counters/gauges/trace;
  * `ui_state_ms`, `llm_state_ms`, `llm_resources_ms`, `llm_cards_ms` exist
    after N ui_state calls and have a well-formed stats row;
  * counts are monotonic across calls;
  * with AGENT_PERF_TRACE=1 the shutdown line `AGENT_METRICS exit {...}` lands
    in the editor log.

Run: python tests/g417_view_projector.py --exe <editor console exe> [--keep]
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
TOKEN = "g417-view-projector-token"
PROJECT_NAME = "g417-view-projector"

PROJECT_GODOT = """; Engine configuration file.
config_version=5

[application]

config/name="g417-view-projector"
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


def _stats_row(metrics: dict, name: str) -> dict:
    return metrics.get("metrics", {}).get(name, {})


def _row_well_formed(row: dict) -> bool:
    if not isinstance(row, dict) or any(key not in row for key in STAT_KEYS):
        return False
    try:
        return (
            int(row["count"]) > 0
            and float(row["min_ms"]) <= float(row["p50_ms"]) <= float(row["max_ms"])
            and float(row["min_ms"]) <= float(row["p95_ms"]) <= float(row["max_ms"])
            and float(row["min_ms"]) <= float(row["p99_ms"]) <= float(row["max_ms"])
            and int(row["samples"]) > 0
        )
    except (TypeError, ValueError):
        return False


def run(exe: Path, keep: bool, timeout: float) -> int:
    tmp = Path(tempfile.mkdtemp(prefix="g417-view-projector-"))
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

    log = tmp / "g417.log"
    proc, client = _boot(exe, project, log, timeout)
    exit_code = None
    try:
        check_once = False
        for _ in range(5):
            ui = client.call("agent/ui_state", {})
            check_once = isinstance(ui.get("result"), dict) and ui["result"].get("ok") is True
        check("ui_state answers ok", check_once, ui.get("result", {}).get("ok"))

        started = time.perf_counter()
        first = client.call("agent/metrics", {}).get("result", {})
        metrics_call_ms = (time.perf_counter() - started) * 1000.0
        first.get("metrics", {})

        check("metrics ok", first.get("ok") is True, first.get("ok"))
        check(
            "metrics sections",
            all(isinstance(first.get(key), dict) for key in ("metrics", "counters", "gauges")),
            list(first.keys()),
        )
        check("trace flag reflects AGENT_PERF_TRACE=1", first.get("trace") is True, first.get("trace"))
        check("ui_state timed", _row_well_formed(_stats_row(first, "ui_state_ms")), _stats_row(first, "ui_state_ms"))
        check("llm_state timed", _row_well_formed(_stats_row(first, "llm_state_ms")), _stats_row(first, "llm_state_ms"))
        check(
            "resources timed",
            _row_well_formed(_stats_row(first, "llm_resources_ms")),
            _stats_row(first, "llm_resources_ms"),
        )
        check("cards timed", _row_well_formed(_stats_row(first, "llm_cards_ms")), _stats_row(first, "llm_cards_ms"))
        check(
            "ui_state counted every call",
            int(_stats_row(first, "ui_state_ms").get("count", 0)) >= 5,
            _stats_row(first, "ui_state_ms").get("count"),
        )
        check("metrics call is cheap", metrics_call_ms < 1000.0, f"{metrics_call_ms:.2f} ms")

        for _ in range(3):
            client.call("agent/ui_state", {})
        second = client.call("agent/metrics", {}).get("result", {})
        first_count = int(_stats_row(first, "ui_state_ms").get("count", 0))
        second_count = int(_stats_row(second, "ui_state_ms").get("count", 0))
        check("counts increase monotonically", second_count >= first_count + 3, (first_count, second_count))

        baseline = {
            "metrics_call_ms": round(metrics_call_ms, 3),
            "ui_state_p50_ms": _stats_row(first, "ui_state_ms").get("p50_ms"),
            "ui_state_p95_ms": _stats_row(first, "ui_state_ms").get("p95_ms"),
            "llm_state_p50_ms": _stats_row(first, "llm_state_ms").get("p50_ms"),
            "llm_resources_p50_ms": _stats_row(first, "llm_resources_ms").get("p50_ms"),
            "llm_cards_p50_ms": _stats_row(first, "llm_cards_ms").get("p50_ms"),
        }
        print("G417_BASELINE=" + json.dumps(baseline, sort_keys=True))

        # Graceful shutdown so deinitialize() runs and prints the trace line.
        try:
            client.call(
                "tools/call", {"name": "engine.quit", "arguments": {"exit_code": 0}, "confirm": True}, timeout=10.0
            )
        except (OSError, RuntimeError):
            pass
        deadline = time.time() + 25.0
        while proc.poll() is None and time.time() < deadline:
            time.sleep(0.1)
        exit_code = proc.poll()
        if exit_code is None:
            subprocess.run(["taskkill", "/T", "/F", "/PID", str(proc.pid)], capture_output=True, text=True)
            proc.wait(timeout=20)
    finally:
        client.close()
        if proc.poll() is None:
            subprocess.run(["taskkill", "/T", "/F", "/PID", str(proc.pid)], capture_output=True, text=True)
            try:
                proc.wait(timeout=20)
            except subprocess.TimeoutExpired:
                proc.kill()

    text = log.read_text(encoding="utf-8", errors="replace") if log.exists() else ""
    check("trace line on shutdown", "AGENT_METRICS exit {" in text, text[-800:].replace("\n", " | "))

    failed = 0
    for name, ok, detail in checks:
        if ok:
            print("G417_PASS=", name)
        else:
            failed += 1
            print("G417_FAIL=", name, " ", detail[:400])
    print(f"G417_TOTAL={len(checks)} G417_FAILED={failed}")
    if failed == 0 and not keep:
        shutil.rmtree(tmp, ignore_errors=True)
        if user_dir is not None:
            shutil.rmtree(user_dir, ignore_errors=True)
    else:
        print(f"G417_PROJECT={project}")
    return 1 if failed else 0


def main() -> int:
    parser = argparse.ArgumentParser(description="G417 view-projection metrics baseline")
    parser.add_argument("--exe", default=str(DEFAULT_EXE))
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=240.0)
    args = parser.parse_args()
    return run(Path(args.exe), args.keep, args.timeout)


if __name__ == "__main__":
    sys.exit(main())
