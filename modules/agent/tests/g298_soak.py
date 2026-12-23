#!/usr/bin/env python3
"""G298 — soak: many tool calls in one long-lived editor process.

Every existing probe starts an editor, does a handful of calls and exits. A
real agent session keeps the same process alive for hundreds of calls, which is
exactly where a missing unref, an unclosed FileAccess or a growing map shows up.
This driver runs a fixed mix of reads, staged writes, direct batch writes and
scene queries, and samples peak memory and handle count as it goes.

Usage:
  python tests/g298_soak.py
  python tests/g298_soak.py --rounds 300 --json D:/tmp/soak.json
"""

from __future__ import annotations

import argparse
import ctypes
import json
import os
import shutil
import socket
import statistics
import subprocess
import sys
import tempfile
import time
from ctypes import wintypes
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g7-project"
DEFAULT_EXE = Path(os.environ.get("AGENT_TEST_EXE", r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe"))
TOKEN = "g298-soak-token"


class ProcessMemoryCounters(ctypes.Structure):
    _fields_ = [
        ("cb", wintypes.DWORD),
        ("PageFaultCount", wintypes.DWORD),
        ("PeakWorkingSetSize", ctypes.c_size_t),
        ("WorkingSetSize", ctypes.c_size_t),
        ("QuotaPeakPagedPoolUsage", ctypes.c_size_t),
        ("QuotaPagedPoolUsage", ctypes.c_size_t),
        ("QuotaPeakNonPagedPoolUsage", ctypes.c_size_t),
        ("QuotaNonPagedPoolUsage", ctypes.c_size_t),
        ("PagefileUsage", ctypes.c_size_t),
        ("PeakPagefileUsage", ctypes.c_size_t),
    ]


TH32CS_SNAPPROCESS = 0x2


class ProcessEntry32(ctypes.Structure):
    _fields_ = [
        ("dwSize", wintypes.DWORD),
        ("cntUsage", wintypes.DWORD),
        ("th32ProcessID", wintypes.DWORD),
        ("th32DefaultHeapID", ctypes.c_void_p),
        ("th32ModuleID", wintypes.DWORD),
        ("cntThreads", wintypes.DWORD),
        ("th32ParentProcessID", wintypes.DWORD),
        ("pcPriClassBase", ctypes.c_long),
        ("dwFlags", wintypes.DWORD),
        ("szExeFile", ctypes.c_char * 260),
    ]


def child_pid_of(parent_pid: int) -> int:
    """The console binary is only a launcher: the editor that does the work is
    its child. Sampling the launcher reports a 7 MB shell and hides every leak."""
    if os.name != "nt":
        return 0
    snapshot = ctypes.windll.kernel32.CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0)
    if snapshot == wintypes.HANDLE(-1).value:
        return 0
    entry = ProcessEntry32()
    entry.dwSize = ctypes.sizeof(entry)
    found = 0
    try:
        ok = ctypes.windll.kernel32.Process32First(snapshot, ctypes.byref(entry))
        while ok:
            if entry.th32ParentProcessID == parent_pid:
                found = int(entry.th32ProcessID)
                break
            ok = ctypes.windll.kernel32.Process32Next(snapshot, ctypes.byref(entry))
    finally:
        ctypes.windll.kernel32.CloseHandle(snapshot)
    return found


def sample_process(pid: int) -> dict:
    """Working set in MiB and handle count, straight from the OS."""
    out = {"rss_mb": 0.0, "handles": 0}
    if os.name != "nt":
        try:
            with open(f"/proc/{pid}/status", encoding="utf-8") as handle:
                for line in handle:
                    if line.startswith("VmRSS:"):
                        out["rss_mb"] = round(int(line.split()[1]) / 1024.0, 1)
                        break
            out["handles"] = len(os.listdir(f"/proc/{pid}/fd"))
        except OSError:
            pass
        return out
    handle = ctypes.windll.kernel32.OpenProcess(0x1000, False, pid)
    if not handle:
        return out
    try:
        counters = ProcessMemoryCounters()
        counters.cb = ctypes.sizeof(counters)
        if ctypes.windll.psapi.GetProcessMemoryInfo(handle, ctypes.byref(counters), counters.cb):
            out["rss_mb"] = round(counters.WorkingSetSize / (1024 * 1024), 1)
        count = ctypes.c_uint32(0)
        if ctypes.windll.kernel32.GetProcessHandleCount(handle, ctypes.byref(count)):
            out["handles"] = int(count.value)
    finally:
        ctypes.windll.kernel32.CloseHandle(handle)
    return out


def free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
        sock.bind(("127.0.0.1", 0))
        return int(sock.getsockname()[1])


def connect(port: int, timeout: float = 90.0) -> socket.socket:
    deadline = time.time() + timeout
    last: Exception | None = None
    while time.time() < deadline:
        try:
            sock = socket.create_connection(("127.0.0.1", port), timeout=2.0)
            sock.settimeout(60.0)
            return sock
        except OSError as exc:  # noqa: PERF203 - retry loop
            last = exc
            time.sleep(0.25)
    raise RuntimeError(f"cannot connect to external bridge: {last}")


def write_wide_scene(path: Path, n_nodes: int) -> None:
    lines = ['[gd_scene format=3]', '', '[node name="Main" type="Node2D"]', '']
    for i in range(n_nodes):
        lines.append(f'[node name="N{i}" type="Node2D" parent="."]')
        lines.append(f'position = Vector2({(i % 40) * 32}, {(i // 40) * 32})')
        lines.append('')
    path.write_text("\n".join(lines), encoding="utf-8")


class Session:
    def __init__(self, exe: Path, project: Path) -> None:
        self.exe = Path(exe)
        self.project = Path(project)
        self.port = free_port()
        self.log_dir = Path(tempfile.mkdtemp(prefix="g298-soak-"))
        self.log_path = self.log_dir / "engine.log"
        self.proc: subprocess.Popen | None = None
        self.sock: socket.socket | None = None
        self.stream = None
        self.next_id = 1
        self.child_pid = 0

    @property
    def pid(self) -> int:
        return self.child_pid or (int(self.proc.pid) if self.proc is not None else 0)

    def _wait_listen(self, timeout: float = 120.0) -> None:
        deadline = time.time() + timeout
        while time.time() < deadline:
            if self.proc is not None and self.proc.poll() is not None:
                raise RuntimeError(self.log_path.read_text(encoding="utf-8", errors="replace")[-4000:])
            if "AGENT_EXTERNAL_LISTENING" in self.log_path.read_text(encoding="utf-8", errors="replace"):
                return
            time.sleep(0.05)
        raise RuntimeError("external bridge did not start")

    def __enter__(self) -> "Session":
        log = self.log_path.open("w", encoding="utf-8")
        self.proc = subprocess.Popen(
            [
                str(self.exe),
                "--editor",
                "--headless",
                "--path",
                str(self.project),
                f"--agent-external-port={self.port}",
                f"--agent-external-token={TOKEN}",
                "--agent-full",
                # The soak is deliberately faster than a human session; the
                # default per-minute quota would stop it at round 30.
                "--agent-external-quota-per-minute=100000",
            ],
            cwd=self.project,
            stdout=log,
            stderr=subprocess.STDOUT,
            text=True,
        )
        self._wait_listen()
        self.sock = connect(self.port)
        self.stream = self.sock.makefile("rwb")
        reply = self.call("initialize", {"protocolVersion": "2025-06-18", "token": TOKEN})
        if "result" not in reply:
            raise RuntimeError(f"initialize failed: {reply}")
        if os.name == "nt":
            deadline = time.time() + 10.0
            while time.time() < deadline:
                self.child_pid = child_pid_of(int(self.proc.pid))
                if self.child_pid:
                    break
                time.sleep(0.2)
        return self

    def __exit__(self, exc_type, exc, tb) -> None:
        try:
            if self.stream is not None:
                self.stream.close()
        finally:
            if self.sock is not None:
                self.sock.close()
        if self.proc is not None and self.proc.poll() is None:
            self.proc.terminate()
            try:
                self.proc.wait(timeout=10)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait(timeout=10)

    def call(self, method: str, params: dict | None = None) -> dict:
        request: dict = {"jsonrpc": "2.0", "id": self.next_id, "method": method}
        self.next_id += 1
        if params is not None:
            request["params"] = params
        self.stream.write((json.dumps(request, ensure_ascii=False) + "\n").encode("utf-8"))
        self.stream.flush()
        line = self.stream.readline()
        if not line:
            raise RuntimeError("external bridge closed the connection")
        return json.loads(line.decode("utf-8"))

    def tool(self, name: str, args: dict | None = None, *, confirm: bool = False) -> dict:
        params: dict = {"name": name, "arguments": args or {}}
        if confirm:
            params["confirm"] = True
        reply = self.call("tools/call", params)
        if "error" in reply:
            raise RuntimeError(f"{name}: {reply['error']}")
        return reply["result"]["structuredContent"]


def one_round(session: Session, index: int, reuse_paths: bool = False) -> int:
    """A representative mix: three reads, two staged writes, one direct batch
    write, one wide-scene query. Returns the number of calls that succeeded.

    reuse_paths overwrites the same handful of files every round instead of
    minting new ones, which separates "growth caused by the number of distinct
    files the editor now indexes" from "growth caused by the number of calls"."""
    ok = 0
    slot = index % 3 if reuse_paths else index
    for _ in range(3):
        if session.tool("workspace.read", {"path": "res://project.godot"}).get("ok"):
            ok += 1
    for k in range(2):
        reply = session.tool(
            "workspace.write",
            {"path": f"res://soak/w{slot}_{k}.txt", "content": "soak", "overwrite": True},
            confirm=True,
        )
        if reply.get("ok"):
            ok += 1
    reply = session.tool(
        "workspace.batch",
        {
            "operations": [
                {
                    "action": "write",
                    "to": f"res://soak/b{slot}_{k}.bin",
                    "data_base64": "//4=",
                    "overwrite": True,
                    "create_dirs": True,
                }
                for k in range(5)
            ]
        },
        confirm=True,
    )
    if reply.get("ok"):
        ok += 5
    if session.tool("scene.query", {"scene_path": "res://wide.tscn", "depth": 2}).get("ok"):
        ok += 1
    return ok


def run(exe: Path, rounds: int, keep: bool, json_path: Path | None, reuse_paths: bool = False,
        warmup: int = 25) -> int:
    base = Path(tempfile.mkdtemp(prefix="g298-"))
    project = base / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid", "*.import"))
    write_wide_scene(project / "wide.tscn", 400)

    samples: list[dict] = []
    failures = 0
    try:
        with Session(exe, project) as session:
            time.sleep(1.0)
            # Warm up before taking the baseline: a freshly started editor still
            # imports, builds its file cache and fills its pools, which shows up as
            # tens of megabytes of one-off growth and swamps the per-call signal.
            for index in range(1, warmup + 1):
                if one_round(session, index, reuse_paths) == 0:
                    failures += 1
            warm = sample_process(session.pid)
            samples.append({"round": 0, "rss_mb": warm["rss_mb"], "handles": warm["handles"]})

            for index in range(1, rounds + 1):
                calls = one_round(session, index, reuse_paths)
                if calls == 0:
                    failures += 1
                if index % max(1, rounds // 8) == 0:
                    probe = sample_process(session.pid)
                    samples.append(
                        {"round": index, "rss_mb": probe["rss_mb"], "handles": probe["handles"]}
                    )
                    print(
                        f"SOAK round={index} rss_mb={probe['rss_mb']} handles={probe['handles']}",
                        flush=True,
                    )
    finally:
        if keep:
            print(f"BASE={base}", flush=True)
        else:
            shutil.rmtree(base, ignore_errors=True)

    baseline = samples[0]
    final = samples[-1]
    rss_growth = round(final["rss_mb"] - baseline["rss_mb"], 1)
    handle_growth = int(final["handles"]) - int(baseline["handles"])
    drift = [s["rss_mb"] - baseline["rss_mb"] for s in samples[1:]]
    rss_slope = round(statistics.median(drift), 1) if drift else 0.0

    # What this probe can actually prove on a shared box: the handle count and the
    # call failures. Working set is not a leak signal here - the same binary on the
    # same project measured +6.9 MB and +92.8 MB on two runs an hour apart (docs/339),
    # because the editor's own caches and the host's paging dominate the number.
    # RSS is therefore reported and gated only against a gross blow-up; a suspicious
    # curve is a manual follow-up with --rounds, not a red probe.
    half = samples[len(samples) // 2]
    tail_growth = round(final["rss_mb"] - half["rss_mb"], 1)
    limit_rss = 250.0
    limit_tail_rss = 150.0
    limit_handles = 150
    passed = (
        failures == 0
        and rss_growth <= limit_rss
        and tail_growth <= limit_tail_rss
        and handle_growth <= limit_handles
    )

    print(f"SOAK_BASELINE rss_mb={baseline['rss_mb']} handles={baseline['handles']}")
    print(f"SOAK_FINAL rss_mb={final['rss_mb']} handles={final['handles']}")
    print(f"SOAK_GROWTH rss_mb={rss_growth} handles={handle_growth} median_drift_mb={rss_slope}")
    print(f"SOAK_TAIL_GROWTH rss_mb={tail_growth} limit_mb={limit_tail_rss}")
    print(f"SOAK_ROUND_FAILURES={failures}")
    print(f"SOAK_RESULT={'PASS' if passed else 'FAIL'}")

    if json_path is not None:
        json_path.parent.mkdir(parents=True, exist_ok=True)
        json_path.write_text(
            json.dumps(
                {
                    "rounds": rounds,
                    "samples": samples,
                    "rss_growth_mb": rss_growth,
                    "tail_growth_mb": tail_growth,
                    "handle_growth": handle_growth,
                    "limit_rss_mb": limit_rss,
                    "limit_tail_rss_mb": limit_tail_rss,
                    "limit_handles": limit_handles,
                    "round_failures": failures,
                    "result": "PASS" if passed else "FAIL",
                },
                ensure_ascii=False,
                indent=2,
            ),
            encoding="utf-8",
        )
        print(f"SOAK_REPORT={json_path}", flush=True)

    return 0 if passed else 1


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--rounds", type=int, default=200)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--fresh-paths", action="store_true",
                        help="mint new file names every round; measures editor index growth, "
                             "not agent growth, and is not the default")
    parser.add_argument("--json", type=Path, default=None)
    parser.add_argument("--warmup", type=int, default=25,
                        help="rounds thrown away before the memory baseline is taken")
    args = parser.parse_args()
    return run(args.exe, args.rounds, args.keep, args.json, not args.fresh_paths, args.warmup)


if __name__ == "__main__":
    sys.exit(main())
