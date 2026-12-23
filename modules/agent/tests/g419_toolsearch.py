#!/usr/bin/env python3
"""G419 (S0 skeleton): tool-discoverability baseline.

S1 replaces the hard-coded `_is_core_tool_name` list with `core = true` in the
specs and turns `_tool_search` into an indexed, paged search. S0 only records
what the model is handed today so the S1 change can be measured against it:

  * `tools/list` returns the full tool surface (count >= 170) and every entry
    carries name/description/inputSchema;
  * the serialized payload size is recorded (B1/B2 shrink or page this);
  * `agent/metrics` answers with the same snapshot contract and exposes the
    timing rows once an LLM turn has run them (`tool_search_ms` /
    `build_tools_ms` are absent here because no model turn happens);
  * the `agent/snapshot` view stays well-formed.

Run: python tests/g419_toolsearch.py --exe <editor console exe> [--keep]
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
TOKEN = "g419-toolsearch-token"
PROJECT_NAME = "g419-toolsearch"

PROJECT_GODOT = """; Engine configuration file.
config_version=5

[application]

config/name="g419-toolsearch"
config/features=PackedStringArray("4.8")
"""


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


def _search_rows_well_formed(result: dict) -> bool:
    rows = result.get("tools", [])
    if not isinstance(rows, list) or not rows:
        return False
    for row in rows:
        if not isinstance(row, dict):
            return False
        if not isinstance(row.get("name"), str) or not isinstance(row.get("summary"), str):
            return False
        if not isinstance(row.get("capability"), str):
            return False
        if not isinstance(row.get("score"), (int, float)):
            return False
        params = row.get("params")
        if not isinstance(params, list):
            return False
        for param in params:
            if not isinstance(param, dict) or not {"name", "type", "required", "description"} <= set(param):
                return False
    return True


def run(exe: Path, keep: bool, timeout: float) -> int:
    tmp = Path(tempfile.mkdtemp(prefix="g419-toolsearch-"))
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

    log = tmp / "g419.log"
    proc, client = _boot(exe, project, log, timeout)
    try:
        started = time.perf_counter()
        listed = client.call("tools/list", {}).get("result", {})
        list_ms = (time.perf_counter() - started) * 1000.0
        tools = listed.get("tools", [])
        payload_bytes = len(json.dumps(listed, ensure_ascii=False).encode("utf-8"))

        check("tools/list returns the surface", len(tools) >= 170, len(tools))
        check("every tool has name", all(isinstance(t.get("name"), str) and t["name"] for t in tools), "")
        check(
            "every tool has description",
            all(isinstance(t.get("description"), str) and t["description"] for t in tools),
            "",
        )
        check("every tool has inputSchema", all(isinstance(t.get("inputSchema"), dict) for t in tools), "")
        names = {t.get("name") for t in tools}
        check("read tool present", "workspace.read" in names, "workspace.read")
        check("write tool present", "workspace.write" in names, "workspace.write")

        # B2: ranking contract through agent/tools/search (reads the same index
        # the model-facing tool_search uses, without loading anything).
        intents = [
            ("shader", "shader."),
            ("tilemap", "tilemap."),
            ("navigation", "navigation."),
            ("particles", "particles."),
            ("physics", "physics."),
            ("本地化 翻译", "localization."),
            ("git commit", "git.commit"),
            ("断点 调试", "debug."),
            ("export preset", "export.preset"),
            ("bake lightmap", "gi.bake"),
            ("schedule pause resume", "schedule.pause"),
            ("market sha256", "market.install"),
        ]
        hits = 0
        misses = []
        for text, expected in intents:
            reply = client.call("agent/tools/search", {"query": text, "limit": 5})
            result = reply.get("result", {})
            rows = result.get("tools", [])
            top = rows[0].get("name", "") if rows and isinstance(rows[0], dict) else ""
            ok = bool(top) and (top == expected or top.startswith(expected))
            if ok:
                hits += 1
            else:
                misses.append((text, expected, top))
        check("12 long-tail intents hit on first page", hits >= 11, f"{hits}/12 misses={misses}")
        check(
            "search rows carry score and params",
            _search_rows_well_formed(
                client.call("agent/tools/search", {"query": "git commit", "limit": 3}).get("result", {})
            ),
            "",
        )
        core_names = [
            r.get("name")
            for r in client
            .call("agent/tools/search", {"query": "workspace read", "limit": 10})
            .get("result", {})
            .get("tools", [])
        ]
        check("search excludes core tools", "workspace.read" not in core_names, core_names)

        page1 = client.call("agent/tools/search", {"query": "engine", "limit": 3, "offset": 0}).get("result", {})
        page2 = client.call("agent/tools/search", {"query": "engine", "limit": 3, "offset": 3}).get("result", {})
        names1 = [r.get("name") for r in page1.get("tools", [])]
        names2 = [r.get("name") for r in page2.get("tools", [])]
        check(
            "family query is paged",
            len(names1) == 3
            and len(names2) == 3
            and not (set(names1) & set(names2))
            and bool(page1.get("has_more"))
            and int(page1.get("total", 0)) >= 6,
            f"{names1} | {names2} | total={page1.get('total')}",
        )
        check(
            "preview does not load tools", "loaded" in page1 and len(page1.get("loaded", [])) == 0, page1.get("loaded")
        )

        metrics = client.call("agent/metrics", {}).get("result", {})
        check("metrics ok", metrics.get("ok") is True, metrics.get("ok"))
        check(
            "metrics sections",
            all(isinstance(metrics.get(k), dict) for k in ("metrics", "counters", "gauges")),
            list(metrics.keys()),
        )
        check(
            "search time is recorded",
            "tool_search_ms" in metrics.get("metrics", {}),
            sorted(metrics.get("metrics", {}).keys()),
        )
        check(
            "no llm turn means no build_tools sample yet",
            "build_tools_ms" not in metrics.get("metrics", {}),
            sorted(metrics.get("metrics", {}).keys()),
        )

        snapshot = client.call("agent/snapshot", {}).get("result", {})
        snap_tools = snapshot.get("tools", [])
        check(
            "agent/snapshot carries the tool surface",
            isinstance(snap_tools, list) and len(snap_tools) >= 170,
            len(snap_tools) if isinstance(snap_tools, list) else str(type(snap_tools)),
        )

        baseline = {
            "tool_count": len(tools),
            "tools_list_ms": round(list_ms, 3),
            "tools_list_bytes": payload_bytes,
            "intent_hits": hits,
        }
        print("G419_BASELINE=" + json.dumps(baseline, sort_keys=True))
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
            print("G419_PASS=", name)
        else:
            failed += 1
            print("G419_FAIL=", name, " ", detail[:400])
    print(f"G419_TOTAL={len(checks)} G419_FAILED={failed}")
    if failed == 0 and not keep:
        shutil.rmtree(tmp, ignore_errors=True)
        if user_dir is not None:
            shutil.rmtree(user_dir, ignore_errors=True)
    else:
        print(f"G419_PROJECT={project}")
    return 1 if failed else 0


def main() -> int:
    parser = argparse.ArgumentParser(description="G419 tool-discoverability baseline")
    parser.add_argument("--exe", default=str(DEFAULT_EXE))
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=240.0)
    args = parser.parse_args()
    return run(Path(args.exe), args.keep, args.timeout)


if __name__ == "__main__":
    sys.exit(main())
