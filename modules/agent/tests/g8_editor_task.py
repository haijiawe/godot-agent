#!/usr/bin/env python3
"""G8 acceptance: native editor and task tools through the real dispatcher.

Starts a headless editor with the local external bridge, then calls
editor.open / editor.selection / editor.undo and task.plan / task.status.
Every check reads state back from the editor; no tool self-report is trusted.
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
FIXTURE = ROOT / "tests" / "fixtures" / "g8-project"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")
TOKEN = "g8-token"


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
            sock.settimeout(15.0)
            return sock
        except OSError as exc:  # noqa: PERF203 - retry loop
            last = exc
            time.sleep(0.25)
    raise RuntimeError(f"cannot connect to external bridge: {last}")


class Client:
    def __init__(self, sock: socket.socket) -> None:
        self.sock = sock
        self.file = sock.makefile("rwb")
        self.next_id = 1

    def call(self, method: str, params: dict | None = None) -> dict:
        request: dict = {"jsonrpc": "2.0", "id": self.next_id, "method": method}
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


def _structured(reply: dict) -> dict:
    if "error" in reply:
        raise RuntimeError(f"JSON-RPC error: {reply['error']}")
    return reply.get("result", {}).get("structuredContent", {})


def _tool(client: Client, name: str, arguments: dict, dry_run: bool = False) -> dict:
    reply = client.call(
        "tools/call",
        {"name": name, "arguments": arguments, "dry_run": dry_run},
    )
    result = reply.get("result", {})
    structured = result.get("structuredContent", {})
    if result.get("isError") is True:
        raise RuntimeError(
            f"{name} failed: code={structured.get('code')} message={structured.get('message')} "
            f"data={json.dumps(structured.get('data', {}), ensure_ascii=False)}"
        )
    return structured.get("data", {})


def _expect(condition: bool, name: str, detail: object = None) -> None:
    if condition:
        print(f"G8_PASS={name}")
        return
    print(f"G8_FAIL={name} {json.dumps(detail, ensure_ascii=False)}")
    raise AssertionError(name)


def _node_paths(data: dict) -> list[str]:
    return [str(node.get("path", "")) for node in data.get("nodes", []) if isinstance(node, dict)]


def run(exe: Path, keep: bool, timeout: float) -> None:
    port = _free_port()
    tmp = Path(tempfile.mkdtemp(prefix="g8-editor-task-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid"))
    log_path = tmp / "g8.log"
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
    client: Client | None = None
    try:
        client = Client(_connect(port))
        init = client.call("initialize", {"token": TOKEN})
        _expect(init["result"]["serverInfo"]["name"] == "godot-agent-v2", "initialize", init)

        listed = client.call("tools/list", {})
        tools = listed["result"]["tools"]
        names = {tool["name"] for tool in tools}
        _expect(len(tools) >= 28, "tool_count", len(tools))
        for name in ("editor.open", "editor.selection", "editor.undo", "task.plan", "task.status"):
            _expect(name in names, f"visible_{name.replace('.', '_')}", sorted(names))
        task_schema = next(tool for tool in tools if tool["name"] == "task.plan")["inputSchema"]
        _expect(task_schema["properties"]["steps"]["type"] == "array", "task_steps_schema", task_schema)

        opened = _tool(client, "scene.open", {"path": "res://g8_main.tscn"})
        _expect(bool(opened.get("applied")), "scene_open_applied", opened)

        selection = _tool(client, "editor.selection", {})
        _expect(int(selection.get("count", -1)) == 0, "selection_initially_empty", selection)
        _expect(selection.get("scene_root") == "/root/Main", "selection_scene_root", selection)

        selected = _tool(client, "editor.selection", {"paths": ["/root/Main/Box"]})
        _expect(bool(selected.get("applied")), "selection_set_applied", selected)
        _expect(int(selected.get("count", 0)) == 1, "selection_set_count", selected)
        _expect(_node_paths(selected) == ["/root/Main/Box"], "selection_set_path", selected)

        read_back = _tool(client, "editor.selection", {})
        _expect(int(read_back.get("count", -1)) == 1, "selection_read_back_count", read_back)
        _expect(_node_paths(read_back) == ["/root/Main/Box"], "selection_read_back_path", read_back)

        cleared = _tool(client, "editor.selection", {"clear": True})
        _expect(bool(cleared.get("applied")), "selection_clear_applied", cleared)
        _expect(int(cleared.get("count", -1)) == 0, "selection_clear_count", cleared)

        script_open = _tool(client, "editor.open", {"path": "g8_target.gd", "line": 3, "column": 1})
        _expect(bool(script_open.get("applied")), "editor_open_applied", script_open)
        _expect(str(script_open.get("current_path", "")).endswith("g8_target.gd"), "editor_open_path", script_open)
        _expect(int(script_open.get("cursor_line", -1)) == 3, "editor_open_cursor_line", script_open)
        _expect(int(script_open.get("cursor_column", -1)) == 1, "editor_open_cursor_column", script_open)

        created = _tool(
            client,
            "scene.mutate",
            {
                "operations": [
                    {"op": "create", "parent": "/root/Main", "type": "Node2D", "name": "UndoBox"},
                ]
            },
        )
        _expect(bool(created.get("applied")), "scene_mutate_create", created)
        before_undo = _tool(client, "scene.query", {"root": "/root/Main", "depth": 1})
        _expect("/root/Main/UndoBox" in _node_paths(before_undo), "undo_target_present", _node_paths(before_undo))

        undone = _tool(client, "editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})
        _expect(bool(undone.get("applied")), "editor_undo_applied", undone)
        _expect(int(undone.get("steps_applied", 0)) == 1, "editor_undo_steps", undone)
        actions = undone.get("action_names", [])
        _expect(bool(actions) and str(actions[0]).startswith("Agent:"), "editor_undo_agent_action", undone)
        after_undo = _tool(client, "scene.query", {"root": "/root/Main", "depth": 1})
        _expect("/root/Main/UndoBox" not in _node_paths(after_undo), "editor_undo_removed", _node_paths(after_undo))

        redone = _tool(client, "editor.undo", {"mode": "redo", "steps": 1, "agent_only": True})
        _expect(bool(redone.get("applied")), "editor_redo_applied", redone)
        after_redo = _tool(client, "scene.query", {"root": "/root/Main", "depth": 1})
        _expect("/root/Main/UndoBox" in _node_paths(after_redo), "editor_redo_restored", _node_paths(after_redo))

        planned = _tool(
            client,
            "task.plan",
            {
                "title": "G8 plan",
                "steps": [
                    {"id": "s1", "intent": "read project", "tool": "workspace.read"},
                    {"id": "s2", "intent": "open scene", "tool": "scene.open"},
                ],
                "acceptance": ["project file read"],
            },
        )
        task_id = str(planned.get("task_id", ""))
        _expect(bool(planned.get("applied")) and task_id, "task_plan_applied", planned)
        _expect(int(planned.get("step_count", 0)) == 2, "task_plan_steps", planned)
        _expect(planned.get("state") == "planning", "task_plan_state", planned)

        status = _tool(client, "task.status", {"task_id": task_id})
        _expect(bool(status.get("found")), "task_status_found", status)
        _expect(status.get("state") == "planning", "task_status_initial_state", status)

        _tool(client, "workspace.read", {"path": "project.godot"})
        after_read = _tool(client, "task.status", {})
        steps = {str(step.get("id")): step for step in after_read.get("steps", [])}
        _expect(steps.get("s1", {}).get("state") == "done", "task_step_recorded", steps)
        _expect(after_read.get("state") == "executing", "task_state_executing", after_read)

        _tool(client, "scene.open", {"path": "res://g8_main.tscn"})
        after_open = _tool(client, "task.status", {})
        _expect({str(step.get("id")): step.get("state") for step in after_open.get("steps", [])} == {"s1": "done", "s2": "done"}, "task_all_steps_done", after_open)
        _expect(after_open.get("state") == "verifying", "task_state_verifying", after_open)

        preview = _tool(
            client,
            "task.plan",
            {"title": "preview", "steps": [{"intent": "preview only"}]},
            dry_run=True,
        )
        _expect(not bool(preview.get("applied")), "task_plan_dry_run", preview)
        still = _tool(client, "task.status", {})
        _expect(still.get("task_id") == task_id, "task_dry_run_no_replace", still)

        failed_plan = _tool(
            client,
            "task.plan",
            {"title": "failure", "steps": [{"id": "f1", "intent": "read missing", "tool": "workspace.read"}]},
        )
        _expect(bool(failed_plan.get("applied")), "task_failure_plan", failed_plan)

        for attempt in range(2):
            reply = client.call(
                "tools/call",
                {"name": "workspace.read", "arguments": {"path": "missing-g8.txt"}},
            )
            _expect(bool(reply["result"].get("isError")), f"task_failure_tool_{attempt + 1}", reply)

        failed_status = _tool(client, "task.status", {})
        failed_steps = {str(step.get("id")): step for step in failed_status.get("steps", [])}
        _expect(failed_steps.get("f1", {}).get("state") == "failed", "task_failure_step", failed_steps)
        _expect(failed_status.get("state") == "failed", "task_failure_state", failed_status)
        _expect(failed_steps.get("f1", {}).get("first_error_code") == "not_found", "task_failure_root_cause", failed_steps)

        missing = client.call("tools/call", {"name": "task.status", "arguments": {"task_id": "task-does-not-exist"}})
        _expect(bool(missing["result"].get("isError")), "task_status_missing", missing)
        _expect(_structured(missing).get("code") == "not_found", "task_status_missing_code", missing)

        snapshot = client.call("agent/snapshot", {})
        _expect(isinstance(snapshot["result"].get("task"), dict), "snapshot_has_task", snapshot)

        print(f"G8_LOG={log_path}")
        print("G8_RESULT=PASS")
        print("G8_FAILURES=0")
    finally:
        if client is not None:
            client.close()
        proc.terminate()
        try:
            proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            subprocess.run(["taskkill", "/PID", str(proc.pid), "/T", "/F"], capture_output=True)
        log.close()
        if not keep:
            shutil.rmtree(tmp, ignore_errors=True)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=120.0)
    args = parser.parse_args()
    if not args.exe.exists():
        print(f"G8_ERROR=missing executable {args.exe}", file=sys.stderr)
        return 2
    try:
        run(args.exe, args.keep, args.timeout)
    except Exception as exc:  # noqa: BLE001 - driver reports the failure
        print(f"G8_RESULT=FAIL: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
