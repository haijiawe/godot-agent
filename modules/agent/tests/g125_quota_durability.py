#!/usr/bin/env python3
"""G125 persistent external-bridge quota durability.

Covers the boundary left by G123:
- ledger save uses .tmp + rename, and normal saves leave no .tmp;
- a crash between write and rename is recovered from .tmp;
- a corrupt main ledger fails closed instead of silently starting empty.

Standard library only.
"""

from __future__ import annotations

import argparse
import hashlib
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
FIXTURE = ROOT / "tests" / "fixtures" / "g7-project"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")
TOKEN = "g125-token"
TOKEN_KEY = hashlib.sha256(TOKEN.encode("utf-8")).hexdigest()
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


def _base_cmd(exe: Path, project: Path, quota_file: Path, port: int) -> list[str]:
    return [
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
    ]


def _start_engine(exe: Path, project: Path, quota_file: Path, log_path: Path) -> tuple[subprocess.Popen, Client, int]:
    port = _free_port()
    log = log_path.open("w", encoding="utf-8")
    proc = subprocess.Popen(
        _base_cmd(exe, project, quota_file, port),
        cwd=project,
        stdout=log,
        stderr=subprocess.STDOUT,
        text=True,
    )
    try:
        client = Client(_connect(port))
        _init(client)
    except Exception:
        _kill_tree(proc)
        log.close()
        raise
    return proc, client, port


def _kill_tree(proc: subprocess.Popen) -> None:
    if proc.poll() is None:
        if os.name == "nt":
            subprocess.run(["taskkill", "/PID", str(proc.pid), "/T", "/F"], capture_output=True)
        else:
            proc.kill()
    try:
        proc.wait(timeout=10)
    except subprocess.TimeoutExpired:
        pass


def _stop_engine(proc: subprocess.Popen, client: Client) -> None:
    client.close()
    _kill_tree(proc)


def _start_expect_failure(exe: Path, project: Path, quota_file: Path, log_path: Path) -> tuple[str, int]:
    port = _free_port()
    log = log_path.open("w", encoding="utf-8")
    proc = subprocess.Popen(
        _base_cmd(exe, project, quota_file, port),
        cwd=project,
        stdout=log,
        stderr=subprocess.STDOUT,
        text=True,
    )
    deadline = time.time() + 15
    while time.time() < deadline:
        text = log_path.read_text(encoding="utf-8", errors="replace") if log_path.exists() else ""
        if "AGENT_EXTERNAL_LISTEN_FAILED" in text:
            break
        if proc.poll() is not None:
            break
        time.sleep(0.1)
    text = log_path.read_text(encoding="utf-8", errors="replace") if log_path.exists() else ""
    _kill_tree(proc)
    log.close()
    return text, port


def _wait_for_ledger(quota_file: Path, timeout: float = 5.0) -> dict:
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


def _write_ledger(path: Path, count: int, window_start_us: int) -> dict:
    data = {
        "version": 1,
        "limit": LIMIT,
        "window_seconds": WINDOW_SECONDS,
        "buckets": {TOKEN_KEY: {"window_start_us": window_start_us, "count": count}},
    }
    path.write_text(json.dumps(data), encoding="utf-8")
    return data


def _set_mtime(path: Path, when: float) -> None:
    os.utime(path, (when, when))


def run_once(exe: Path, keep: bool) -> None:
    tmp = Path(tempfile.mkdtemp(prefix="g125-quota-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project)
    quota_file = tmp / "quota.json"
    tmp_file = quota_file.with_suffix(".json.tmp")

    # 1. Normal save: the ledger is complete, and no .tmp is left behind.
    proc, client, _ = _start_engine(exe, project, quota_file, tmp / "run1.log")
    try:
        for i in range(LIMIT):
            reply = _read(client, 10 + i)
            assert "result" in reply and reply["result"]["isError"] is False, reply
        limited = _read(client, 20)
        assert limited.get("error", {}).get("code") == -32000, limited
        time.sleep(1.5)  # let the IO thread flush the ledger
    finally:
        _stop_engine(proc, client)

    ledger = _wait_for_ledger(quota_file)
    assert ledger.get("version") == 1, ledger
    assert int(ledger.get("limit", -1)) == LIMIT, ledger
    assert int(ledger.get("window_seconds", -1)) == WINDOW_SECONDS, ledger
    buckets = ledger.get("buckets", {})
    assert len(buckets) == 1, ledger
    entry = next(iter(buckets.values()))
    assert int(entry["count"]) == LIMIT, ledger
    assert not tmp_file.exists(), "normal save must not leave a .tmp file"

    # 2. Restart: the ledger blocks the same token without resetting.
    proc2, client2, _ = _start_engine(exe, project, quota_file, tmp / "run2.log")
    try:
        blocked = _read(client2, 30)
        assert blocked.get("error", {}).get("code") == -32000, blocked
        stats = client2.call("agent/stats", {}, 31)["result"]["external"]
        assert stats["persistent_quota"] is True, stats
        assert stats["quota_recovered"] is False, stats
        assert int(stats["quota_buckets"]) == 1, stats
    finally:
        _stop_engine(proc2, client2)

    # 3. Crash before rename: main is missing, .tmp holds the newer ledger.
    ledger = _wait_for_ledger(quota_file)
    _write_ledger(tmp_file, LIMIT, int(ledger["buckets"][TOKEN_KEY]["window_start_us"]))
    quota_file.unlink()
    proc3, client3, _ = _start_engine(exe, project, quota_file, tmp / "run3.log")
    try:
        recovered = _read(client3, 40)
        assert recovered.get("error", {}).get("code") == -32000, recovered
        stats = client3.call("agent/stats", {}, 41)["result"]["external"]
        assert stats["quota_recovered"] is True, stats
    finally:
        _stop_engine(proc3, client3)
    assert quota_file.exists(), "recovered ledger must be renamed back to the main path"
    assert not tmp_file.exists(), "recovered .tmp must be consumed"

    # 4. Newer .tmp wins over an older valid main ledger.
    base_window = int(_wait_for_ledger(quota_file)["buckets"][TOKEN_KEY]["window_start_us"])
    _write_ledger(quota_file, 0, base_window)
    _write_ledger(tmp_file, LIMIT, base_window)
    now = time.time()
    _set_mtime(quota_file, now - 60)
    _set_mtime(tmp_file, now)
    proc4, client4, _ = _start_engine(exe, project, quota_file, tmp / "run4.log")
    try:
        blocked = _read(client4, 50)
        assert blocked.get("error", {}).get("code") == -32000, blocked
        stats = client4.call("agent/stats", {}, 51)["result"]["external"]
        assert stats["quota_recovered"] is True, stats
    finally:
        _stop_engine(proc4, client4)

    # 5. Corrupt main ledger is fail-closed, even when .tmp is valid.
    quota_file.write_text("{not-json", encoding="utf-8")
    _write_ledger(tmp_file, LIMIT, 1)
    text, port = _start_expect_failure(exe, project, quota_file, tmp / "run5.log")
    assert "AGENT_EXTERNAL_QUOTA_LOAD_ERROR" in text, text
    assert "AGENT_EXTERNAL_LISTEN_FAILED" in text, text
    assert "AGENT_EXTERNAL_LISTENING" not in text, text
    try:
        socket.create_connection(("127.0.0.1", port), timeout=0.5)
    except OSError:
        pass
    else:
        raise AssertionError("bridge listened with a corrupt quota ledger")

    print(f"G125_LOG={tmp / 'run1.log'}")
    print("G125_QUOTA_DURABILITY=PASS")
    if not keep:
        shutil.rmtree(tmp, ignore_errors=True)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    args = parser.parse_args()
    if not args.exe.exists():
        print(f"G125_ERROR=missing executable {args.exe}", file=sys.stderr)
        return 2
    try:
        run_once(args.exe, args.keep)
    except Exception as exc:  # noqa: BLE001 - driver reports the failure
        print(f"G125_RESULT=FAIL: {exc}", file=sys.stderr)
        return 1
    print("G125_RESULT=PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
