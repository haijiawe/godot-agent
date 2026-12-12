#!/usr/bin/env python3
"""G297 — wall-clock performance baseline.

Four things have never been measured: editor startup, a wide-scene query, a
100-file batch write, and what the sandbox modes cost on top of those. Every
number here is measured around a real external-bridge call against a real
headless editor, so nothing is inferred from the engine's own reporting.

Usage:
  python benchmarks/g297_perf_baseline.py
  python benchmarks/g297_perf_baseline.py --nodes 400 --samples 5 --json D:/tmp/perf.json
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
TOKEN = "g297-perf-token"
MODES = ("workspace_write", "read_only", "danger_full_access")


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
    """A flat scene with n_nodes siblings, which is the payload scene_query has
    to serialise. Generated rather than built through tool calls so the
    measurement is about read cost, not write throughput."""
    lines = ['[gd_scene format=3]', '', '[node name="Main" type="Node2D"]', '']
    for i in range(n_nodes):
        lines.append(f'[node name="N{i}" type="Node2D" parent="."]')
        lines.append(f'position = Vector2({(i % 40) * 32}, {(i // 40) * 32})')
        lines.append('')
    path.write_text("\n".join(lines), encoding="utf-8")


def strip_section(text: str, section: str) -> str:
    out: list[str] = []
    skipping = False
    for line in text.splitlines():
        stripped = line.strip()
        if stripped.startswith("["):
            skipping = stripped == f"[{section}]"
        if not skipping:
            out.append(line)
    return "\n".join(out)


def write_mode(project_godot: Path, mode: str) -> None:
    text = strip_section(project_godot.read_text(encoding="utf-8"), "agent")
    project_godot.write_text(f'{text}\n[agent]\n\nsandbox/mode="{mode}"\n', encoding="utf-8")


class Session:
    def __init__(self, exe: Path, project: Path) -> None:
        self.exe = Path(exe)
        self.project = Path(project)
        self.port = free_port()
        self.log_dir = Path(tempfile.mkdtemp(prefix="g297-perf-"))
        self.log_path = self.log_dir / "engine.log"
        self.proc: subprocess.Popen | None = None
        self.sock: socket.socket | None = None
        self.stream = None
        self.next_id = 1
        self.startup_ms = 0.0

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
        started = time.perf_counter()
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
        self.startup_ms = (time.perf_counter() - started) * 1000.0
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
        if self.stream is None:
            raise RuntimeError("not connected")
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

    def measure(self, name: str, args: dict | None = None, *, confirm: bool = False) -> tuple[dict, float]:
        started = time.perf_counter()
        result = self.tool(name, args, confirm=confirm)
        return result, (time.perf_counter() - started) * 1000.0


def summary(samples: list[float]) -> dict:
    ordered = sorted(samples)
    return {
        "count": len(ordered),
        "p50_ms": round(statistics.median(ordered), 2),
        "min_ms": round(ordered[0], 2),
        "max_ms": round(ordered[-1], 2),
    }


def batch_args(count: int, create_dirs: bool = True) -> dict:
    return {
        "operations": [
            {
                "action": "write",
                "to": f"res://bench/f{i}.txt",
                "data_base64": "b29r",
                "overwrite": True,
                "create_dirs": create_dirs,
            }
            for i in range(count)
        ]
    }


def batch_binary_args(count: int) -> dict:
    # 0xFF 0xFE is not valid UTF-8, so this takes the direct-write path instead
    # of the review overlay. That is what separates refresh cost from staging.
    return {
        "operations": [
            {
                "action": "write",
                "to": f"res://bench/b{i}.bin",
                "data_base64": "//4=",
                "overwrite": True,
                "create_dirs": True,
            }
            for i in range(count)
        ]
    }


def measure_mode(
    exe: Path, base: Path, mode: str, nodes: int, samples: int, batch_sizes: list[int]
) -> dict:
    project = base / f"proj-{mode}"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid", "*.import"))
    write_wide_scene(project / "wide.tscn", nodes)
    write_mode(project / "project.godot", mode)

    result: dict = {"mode": mode}
    with Session(exe, project) as session:
        result["startup_ms"] = round(session.startup_ms, 2)

        # The directory must exist before the create_dirs A/B below, otherwise
        # the false arm would fail for the wrong reason.
        try:
            session.measure(
                "workspace.batch",
                {"operations": [{"action": "mkdir", "to": "res://bench"}]},
                confirm=True,
            )
        except RuntimeError:
            pass

        reads: list[float] = []
        for _ in range(samples * 4):
            _, ms = session.measure("workspace.read", {"path": "res://project.godot"})
            reads.append(ms)
        result["read"] = summary(reads)

        queries: list[float] = []
        payload: list[int] = []
        for _ in range(samples * 2):
            reply, ms = session.measure(
                "scene.query", {"scene_path": "res://wide.tscn", "depth": 2}
            )
            queries.append(ms)
            payload.append(len(json.dumps(reply.get("data", {}), ensure_ascii=False)))
        result["scene_query"] = summary(queries)
        result["scene_query_payload_bytes"] = int(statistics.median(payload)) if payload else 0

        result["batch"] = []
        for size in batch_sizes:
            times: list[float] = []
            denied = 0
            reason = ""
            for _ in range(samples):
                try:
                    reply, ms = session.measure("workspace.batch", batch_args(size), confirm=True)
                    if reply.get("ok"):
                        times.append(ms)
                    else:
                        denied += 1
                        reason = f"{reply.get('code')}: {reply.get('message')}"
                except RuntimeError as exc:
                    denied += 1
                    reason = str(exc)[:180]
            entry: dict = {"size": size, "denied": denied}
            if reason:
                entry["reason"] = reason
            entry.update(summary(times) if times else {"count": 0})
            result["batch"].append(entry)

        # A single staged write, for contrast with the direct-write batch: it
        # tells us whether the per-file cost is the editor refresh or the
        # staging path.
        writes: list[float] = []
        write_denied = 0
        for i in range(samples * 4):
            try:
                reply, ms = session.measure(
                    "workspace.write",
                    {"path": f"res://bench/w{i}.txt", "content": "ok", "overwrite": True},
                    confirm=True,
                )
                if reply.get("ok"):
                    writes.append(ms)
                else:
                    write_denied += 1
            except RuntimeError:
                write_denied += 1
        result["write_single"] = summary(writes) if writes else {"count": 0}
        result["write_single_denied"] = write_denied

        # Same batch size, forced onto the direct-write plus refresh path.
        binary: list[float] = []
        for _ in range(samples):
            try:
                reply, ms = session.measure(
                    "workspace.batch", batch_binary_args(batch_sizes[-1]), confirm=True
                )
                if reply.get("ok"):
                    binary.append(ms)
            except RuntimeError:
                pass
        result["batch_binary"] = summary(binary) if binary else {"count": 0}
        result["batch_binary_size"] = batch_sizes[-1]

        # create_dirs calls make_dir_recursive once per file; this isolates that
        # cost from the write itself.
        result["batch_create_dirs"] = []
        for create_dirs in (True, False):
            times: list[float] = []
            for _ in range(samples):
                try:
                    reply, ms = session.measure(
                        "workspace.batch",
                        batch_args(batch_sizes[-1], create_dirs),
                        confirm=True,
                    )
                    if reply.get("ok"):
                        times.append(ms)
                except RuntimeError:
                    pass
            entry: dict = {"create_dirs": create_dirs}
            entry.update(summary(times) if times else {"count": 0})
            result["batch_create_dirs"].append(entry)
    return result


def measure_startup(exe: Path, base: Path, mode: str, nodes: int, samples: int) -> dict:
    cold: list[float] = []
    for i in range(max(1, samples // 2)):
        project = base / f"cold-{i}"
        shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid", "*.import"))
        write_wide_scene(project / "wide.tscn", nodes)
        write_mode(project / "project.godot", mode)
        with Session(exe, project) as session:
            cold.append(session.startup_ms)

    warm: list[float] = []
    project = base / f"warm-{mode}"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid", "*.import"))
    write_wide_scene(project / "wide.tscn", nodes)
    write_mode(project / "project.godot", mode)
    for _ in range(max(1, samples // 2)):
        with Session(exe, project) as session:
            warm.append(session.startup_ms)

    return {"cold": summary(cold), "warm": summary(warm)}


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--nodes", type=int, default=400)
    parser.add_argument("--samples", type=int, default=5)
    parser.add_argument("--batch-sizes", type=int, nargs="+", default=[1, 10, 50, 100, 200])
    parser.add_argument("--json", type=Path, default=None)
    parser.add_argument("--keep", action="store_true")
    args = parser.parse_args()

    base = Path(tempfile.mkdtemp(prefix="g297-baseline-"))
    report: dict = {"exe": str(args.exe), "nodes": args.nodes, "samples": args.samples, "modes": []}
    try:
        for mode in MODES:
            print(f"RUN mode={mode}", flush=True)
            entry = measure_mode(args.exe, base, mode, args.nodes, args.samples, args.batch_sizes)
            report["modes"].append(entry)
            largest = entry["batch"][-1]
            print(
                f"MODE={mode} STARTUP_MS={entry['startup_ms']} "
                f"READ_P50_MS={entry['read']['p50_ms']} "
                f"QUERY_P50_MS={entry['scene_query']['p50_ms']} "
                f"PAYLOAD={entry['scene_query_payload_bytes']} "
                f"BATCH{largest['size']}_P50_MS={largest.get('p50_ms')} "
                f"BATCH_DENIED={largest['denied']} "
                f"WRITE_SINGLE_P50_MS={entry['write_single'].get('p50_ms')} "
                f"BATCH_BINARY{entry['batch_binary_size']}_P50_MS={entry['batch_binary'].get('p50_ms')} "
                f"BATCH_CD_TRUE_MS={entry['batch_create_dirs'][0].get('p50_ms')} "
                f"BATCH_CD_FALSE_MS={entry['batch_create_dirs'][1].get('p50_ms')}",
                flush=True,
            )
            for batch_entry in entry["batch"]:
                per_file = (
                    round(batch_entry["p50_ms"] / batch_entry["size"], 2)
                    if batch_entry.get("p50_ms")
                    else None
                )
                print(
                    f"  BATCH size={batch_entry['size']} denied={batch_entry['denied']} "
                    f"p50_ms={batch_entry.get('p50_ms')} per_file_ms={per_file}",
                    flush=True,
                )

        print("RUN startup", flush=True)
        report["startup"] = measure_startup(args.exe, base, "workspace_write", args.nodes, args.samples)
        print(
            f"STARTUP cold_p50_ms={report['startup']['cold']['p50_ms']} "
            f"warm_p50_ms={report['startup']['warm']['p50_ms']}",
            flush=True,
        )
    finally:
        if args.keep:
            print(f"BASE={base}", flush=True)
        else:
            shutil.rmtree(base, ignore_errors=True)

    if args.json is not None:
        args.json.parent.mkdir(parents=True, exist_ok=True)
        args.json.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
        print(f"REPORT={args.json}", flush=True)

    return 0


if __name__ == "__main__":
    sys.exit(main())
