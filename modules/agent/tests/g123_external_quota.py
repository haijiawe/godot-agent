#!/usr/bin/env python3
"""G123 persistent external-bridge quota acceptance.

Verifies the per-token quota ledger survives a bridge restart, keeps counting
tool calls across processes, and resets after its fixed window expires.

Standard library only.
"""

from __future__ import annotations

import argparse
import json
import shutil
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g7-project"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")
TOKEN = "g123-token"
LIMIT = 3
WINDOW_SECONDS = 60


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
    raise RuntimeError(f"cannot connect to external bridge: {last}")


class Client:
    def __init__(self, sock: socket.socket) -> None:
        self.sock = sock
        self.file = sock.makefile("rwb")

    def call(self, method: str, params: dict | None = None, request_id: int = 1) -> dict:
        request: dict = {"jsonrpc": "2.0", "id": request_id, "method": method}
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


def _init(client: Client) -> None:
    reply = client.call("initialize", {"protocolVersion": "2025-06-18", "token": TOKEN}, 1)
    assert reply.get("result", {}).get("serverInfo", {}).get("name") == "godot-agent-v2", reply


def _read(client: Client, request_id: int) -> dict:
    return client.call(
        "tools/call",
        {"name": "workspace.read", "arguments": {"path": "project.godot"}},
        request_id,
    )


def _start_engine(exe: Path, project: Path, quota_file: Path, log_path: Path) -> tuple[subprocess.Popen, Client, int]:
    port = _free_port()
    log = log_path.open("w", encoding="utf-8")
    proc = subprocess.Popen(
        [
            str(exe),
            "--editor",
            "--headless",
            "--path",
            str(project),
            f"--agent-external-port={port}",
            f"--agent-external-token={TOKEN}",
            f"--agent-external-quota-file={quota_file}",
            f"--agent-external-quota-per-minute={LIMIT}",
            f"--agent-external-quota-window-seconds={WINDOW_SECONDS}",
        ],
        cwd=project,
        stdout=log,
        stderr=subprocess.STDOUT,
        text=True,
    )
    try:
        client = Client(_connect(port))
        _init(client)
    except Exception:
        proc.terminate()
        try:
            proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            subprocess.run(["taskkill", "/PID", str(proc.pid), "/T", "/F"], capture_output=True)
        log.close()
        raise
    return proc, client, port


def _stop_engine(proc: subprocess.Popen, client: Client) -> None:
    client.close()
    proc.terminate()
    try:
        proc.wait(timeout=10)
    except subprocess.TimeoutExpired:
        subprocess.run(["taskkill", "/PID", str(proc.pid), "/T", "/F"], capture_output=True)


def _wait_for_quota_file(quota_file: Path, timeout: float = 5.0) -> dict:
    deadline = time.time() + timeout
    while time.time() < deadline:
        if quota_file.exists():
            try:
                data = json.loads(quota_file.read_text(encoding="utf-8"))
                if data.get("buckets"):
                    return data
            except json.JSONDecodeError:
                pass
        time.sleep(0.1)
    raise AssertionError(f"quota file was not written: {quota_file}")


def run_once(exe: Path, keep: bool, timeout: float) -> None:
    tmp = Path(tempfile.mkdtemp(prefix="g123-quota-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project)
    quota_file = tmp / "quota.json"

    proc, client, _ = _start_engine(exe, project, quota_file, tmp / "run1.log")
    try:
        for i in range(LIMIT):
            reply = _read(client, 10 + i)
            assert "result" in reply and reply["result"]["isError"] is False, reply
        limited = _read(client, 20)
        assert limited.get("error", {}).get("code") == -32000, limited
        stats = client.call("agent/stats", {}, 30)["result"]
        assert stats["external"]["persistent_quota"] is True, stats
        assert int(stats["external"]["quota_limit"]) == LIMIT, stats
        assert int(stats["external"]["quota_window_seconds"]) == WINDOW_SECONDS, stats
        assert int(stats["external"]["persisted_rate_limited_requests"]) == 0, stats
        time.sleep(1.5)  # let the IO thread flush the ledger
    finally:
        _stop_engine(proc, client)

    ledger = _wait_for_quota_file(quota_file)
    buckets = ledger.get("buckets", {})
    assert len(buckets) == 1, ledger
    entry = next(iter(buckets.values()))
    assert int(entry["count"]) == LIMIT, ledger

    # A new process with the same token must not reset the counter.
    proc2, client2, _ = _start_engine(exe, project, quota_file, tmp / "run2.log")
    try:
        blocked = _read(client2, 40)
        assert blocked.get("error", {}).get("code") == -32000, blocked
        stats2 = client2.call("agent/stats", {}, 41)["result"]
        assert int(stats2["external"]["persisted_rate_limited_requests"]) >= 1, stats2
        assert int(stats2["external"]["quota_buckets"]) == 1, stats2
        time.sleep(1.2)
    finally:
        _stop_engine(proc2, client2)

    # Move the persisted window into the past; the next process must reset it.
    ledger = json.loads(quota_file.read_text(encoding="utf-8"))
    for entry in ledger["buckets"].values():
        entry["window_start_us"] = int(entry["window_start_us"]) - (WINDOW_SECONDS + 1) * 1_000_000
    quota_file.write_text(json.dumps(ledger), encoding="utf-8")

    proc3, client3, _ = _start_engine(exe, project, quota_file, tmp / "run3.log")
    try:
        passed = _read(client3, 50)
        assert "result" in passed and passed["result"]["isError"] is False, passed
        stats3 = client3.call("agent/stats", {}, 51)["result"]
        assert int(stats3["external"]["persisted_rate_limited_requests"]) == 0, stats3
        print(f"G123_LOG={tmp / 'run3.log'}")
        print("G123_QUOTA=PASS")
    finally:
        _stop_engine(proc3, client3)
        if not keep:
            shutil.rmtree(tmp, ignore_errors=True)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=120.0)
    args = parser.parse_args()
    if not args.exe.exists():
        print(f"G123_ERROR=missing executable {args.exe}", file=sys.stderr)
        return 2
    try:
        run_once(args.exe, args.keep, args.timeout)
    except Exception as exc:  # noqa: BLE001 - driver reports the failure
        print(f"G123_RESULT=FAIL: {exc}", file=sys.stderr)
        return 1
    print("G123_RESULT=PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
