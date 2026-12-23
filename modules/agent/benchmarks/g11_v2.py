"""Minimal NDJSON client for the v2 external bridge.

G11 benchmarks and the 50-node workflow use the same client so the measured
path is exactly the one a real external agent takes: initialize -> tools/call.
Python standard library only.
"""

from __future__ import annotations

import hashlib
import json
import os
import socket
import subprocess
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_EXE = Path(
    os.environ.get("AGENT_TEST_EXE", r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")
)
DEFAULT_FIXTURE = ROOT / "benchmarks" / "fixtures" / "g11-project"


def free_port() -> int:
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        return int(sock.getsockname()[1])


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def wait_for_port(port: int, timeout: float = 60.0, proc: subprocess.Popen | None = None) -> socket.socket:
    deadline = time.perf_counter() + timeout
    last: Exception | None = None
    while time.perf_counter() < deadline:
        if proc is not None and proc.poll() is not None:
            raise RuntimeError(f"engine exited before opening port {port}: {proc.returncode}")
        try:
            sock = socket.create_connection(("127.0.0.1", port), timeout=2.0)
            sock.settimeout(120.0)
            return sock
        except OSError as exc:
            last = exc
            time.sleep(0.15)
    raise RuntimeError(f"port {port} did not open: {last}")


class V2Engine:
    def __init__(
        self,
        exe: Path = DEFAULT_EXE,
        project: Path = DEFAULT_FIXTURE,
        token: str = "g11",
        port: int | None = None,
        timeout: float = 60.0,
        headless: bool = True,
        clients_file: Path | None = None,
        quota_file: Path | None = None,
        quota_limit: int | None = None,
        quota_window_seconds: int | None = None,
    ) -> None:
        self.exe = Path(exe)
        self.project = Path(project)
        self.token = token
        self.clients_file = Path(clients_file) if clients_file is not None else None
        self.quota_file = Path(quota_file) if quota_file is not None else None
        self.quota_limit = quota_limit
        self.quota_window_seconds = quota_window_seconds
        self.port = port or free_port()
        self.timeout = timeout
        self.headless = headless
        self.proc: subprocess.Popen | None = None
        self.sock: socket.socket | None = None
        self.stream = None
        self.log = None
        self.next_id = 1
        self.log_dir: Path | None = None
        self.log_path: Path | None = None

    def __enter__(self) -> V2Engine:
        self.log_dir = Path(tempfile.mkdtemp(prefix="g11-v2-"))
        self.log_path = self.log_dir / "engine.log"
        self.log = self.log_path.open("w", encoding="utf-8")
        cmd = [
            str(self.exe),
            "--editor",
            "--path",
            str(self.project),
            "--agent-allow-danger",
            f"--agent-external-port={self.port}",
            f"--agent-external-token={self.token}",
        ]
        if self.clients_file is not None:
            cmd[-1] = f"--agent-external-clients-file={self.clients_file}"
        if self.quota_file is not None:
            cmd.append(f"--agent-external-quota-file={self.quota_file}")
        if self.quota_limit is not None:
            cmd.append(f"--agent-external-quota-per-minute={self.quota_limit}")
        if self.quota_window_seconds is not None:
            cmd.append(f"--agent-external-quota-window-seconds={self.quota_window_seconds}")
        if self.headless:
            cmd.insert(2, "--headless")
        self.proc = subprocess.Popen(
            cmd,
            cwd=self.project,
            stdout=self.log,
            stderr=subprocess.STDOUT,
            text=True,
        )
        try:
            self.sock = wait_for_port(self.port, self.timeout, self.proc)
            self.stream = self.sock.makefile("rwb")
            reply = self.call("initialize", {"token": self.token})
            if "error" in reply:
                raise RuntimeError(f"initialize failed: {reply['error']}")
        except Exception:
            self.__exit__(None, None, None)
            raise
        return self

    def __exit__(self, exc_type, exc, tb) -> None:
        if self.stream is not None:
            try:
                self.stream.close()
            except OSError:
                pass
            self.stream = None
        if self.sock is not None:
            try:
                self.sock.close()
            except OSError:
                pass
            self.sock = None
        if self.proc is not None and self.proc.poll() is None:
            if os.name == "nt":
                subprocess.run(
                    ["taskkill", "/PID", str(self.proc.pid), "/T", "/F"],
                    capture_output=True,
                    text=True,
                )
            else:
                self.proc.terminate()
            try:
                self.proc.wait(timeout=10)
            except subprocess.TimeoutExpired:
                pass
        self.proc = None
        if self.log is not None:
            try:
                self.log.close()
            except OSError:
                pass
            self.log = None

    def call(self, method: str, params: dict | None = None) -> dict:
        if self.stream is None:
            raise RuntimeError("not connected")
        request = {"jsonrpc": "2.0", "id": self.next_id, "method": method}
        self.next_id += 1
        if params is not None:
            request["params"] = params
        self.stream.write((json.dumps(request, ensure_ascii=False) + "\n").encode("utf-8"))
        self.stream.flush()
        line = self.stream.readline()
        if not line:
            raise RuntimeError("external bridge closed the connection")
        return json.loads(line.decode("utf-8"))

    def tool(self, name: str, args: dict | None = None, *, dry_run: bool = False, confirm: bool = False) -> dict:
        params = {"name": name, "arguments": args or {}, "dry_run": dry_run}
        if confirm:
            params["confirm"] = True
        reply = self.call("tools/call", params)
        if "error" in reply:
            raise RuntimeError(f"{name}: JSON-RPC error {reply['error']}")
        structured = reply["result"]["structuredContent"]
        if not structured.get("ok"):
            raise RuntimeError(
                f"{name}: {structured.get('code')}: {structured.get('message')} {structured.get('data')}"
            )
        return structured

    def measure(self, name: str, args: dict | None = None, *, confirm: bool = False) -> tuple[dict, float]:
        started = time.perf_counter_ns()
        result = self.tool(name, args, confirm=confirm)
        return result, (time.perf_counter_ns() - started) / 1000.0

    def count_nodes(self, prefix: str, root: str = "/root/Main") -> int:
        data = self.tool("scene.query", {"root": root, "depth": 1})["data"]
        return sum(1 for node in data.get("nodes", []) if str(node.get("name", "")).startswith(prefix))

    def external_stats(self) -> dict:
        reply = self.call("external/stats")
        if "error" in reply:
            raise RuntimeError(f"external/stats: {reply['error']}")
        return reply["result"]


def percentile(values: list[float], pct: float) -> float:
    if not values:
        return 0.0
    ordered = sorted(values)
    if len(ordered) == 1:
        return ordered[0]
    rank = (len(ordered) - 1) * pct / 100.0
    low = int(rank)
    high = min(low + 1, len(ordered) - 1)
    frac = rank - low
    return ordered[low] * (1.0 - frac) + ordered[high] * frac
