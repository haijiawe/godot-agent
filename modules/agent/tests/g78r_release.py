#!/usr/bin/env python3
"""G78R release acceptance: 20 real tasks plus fault injection.

The engine runs against a complete studio fixture. A deterministic
OpenAI-compatible mock scripts one tool call per task; the editor probe makes
every decision through AgentHost/tool state, approves write tools, and verifies
the resulting scene, files and project settings.

Standard library only. Usage:
  python tests/g78r_release.py --exe <engine>
"""

from __future__ import annotations

import argparse
import json
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g78r-project"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")
TAG_RE = re.compile(r"\[G78R:([a-z0-9_]+)\]")


def _sse(payload: dict | str) -> str:
    body = payload if isinstance(payload, str) else json.dumps(payload, ensure_ascii=False)
    return f"data: {body}\n\n"


def _tool_call(call_id: str, name: str, args: dict) -> str:
    return (
        _sse({"choices": [{"delta": {"role": "assistant"}}]})
        + _sse(
            {
                "choices": [
                    {
                        "delta": {
                            "tool_calls": [
                                {
                                    "index": 0,
                                    "id": call_id,
                                    "type": "function",
                                    "function": {"name": name, "arguments": json.dumps(args)},
                                }
                            ]
                        }
                    }
                ]
            }
        )
        + _sse({"choices": [{"delta": {}, "finish_reason": "tool_calls"}]})
        + _sse({"choices": [], "usage": {"prompt_tokens": 200, "completion_tokens": 20}})
        + _sse("[DONE]")
    )


def _final(text: str) -> str:
    return (
        _sse({"choices": [{"delta": {"role": "assistant", "content": text}}]})
        + _sse({"choices": [{"delta": {}, "finish_reason": "stop"}]})
        + _sse({"choices": [], "usage": {"prompt_tokens": 200, "completion_tokens": 20}})
        + _sse("[DONE]")
    )


def _error(message: str) -> str:
    return _sse({"error": {"message": message}})


TASKS: dict[str, list[tuple[str, dict]]] = {
    "read_project": [("workspace_read", {"path": "project.godot"})],
    "search_needle": [("workspace_search", {"query": "G78R_NEEDLE_731", "max_results": 5})],
    "symbols": [("workspace_symbols", {"paths": ["scripts/player.gd"], "max_results": 50})],
    "scene_query": [("scene_query", {"scene_path": "res://main.tscn", "depth": 2})],
    "diagnostics": [("workspace_diagnostics", {"paths": ["scripts/player.gd"]})],
    "create_node": [
        (
            "scene_mutate",
            {
                "scene_path": "res://main.tscn",
                "operations": [
                    {"op": "create", "parent": "/root/Main", "name": "AgentMarker", "type": "Node3D"}
                ],
            },
        )
    ],
    "set_position": [
        (
            "scene_mutate",
            {
                "scene_path": "res://main.tscn",
                "operations": [
                    {
                        "op": "set",
                        "node": "/root/Main/AgentMarker",
                        "properties": {"position": [1, 2, 3]},
                    }
                ],
            },
        )
    ],
    "rename_node": [
        (
            "scene_mutate",
            {
                "scene_path": "res://main.tscn",
                "operations": [
                    {
                        "op": "set",
                        "node": "/root/Main/AgentMarker",
                        "properties": {"name": "AgentMarkerRenamed"},
                    }
                ],
            },
        )
    ],
    "duplicate_player": [
        (
            "scene_mutate",
            {
                "scene_path": "res://main.tscn",
                "operations": [{"op": "duplicate", "node": "/root/Main/Player", "name": "PlayerClone"}],
            },
        )
    ],
    "reparent_clone": [
        (
            "scene_mutate",
            {
                "scene_path": "res://main.tscn",
                "operations": [
                    {"op": "reparent", "node": "/root/Main/PlayerClone", "parent": "/root/Main/World"}
                ],
            },
        )
    ],
    "remove_clone": [
        (
            "scene_mutate",
            {
                "scene_path": "res://main.tscn",
                "operations": [{"op": "delete", "node": "/root/Main/World/PlayerClone"}],
            },
        )
    ],
    "query_material": [("resource_query", {"path": "res://materials/ground.tres"})],
    "query_theme": [("theme_query", {"path": "res://ui/theme.tres"})],
    "query_locale": [("localization_query", {"include_messages": True})],
    "project_query": [("project_query", {"include_presets": True})],
    "project_input": [
        (
            "project_input",
            {
                "action": "set",
                "name": "agent_test",
                "events": [{"type": "key", "keycode": "Space"}],
                "save": False,
            },
        )
    ],
    "animation_query": [
        ("animation_query", {"node": "/root/Main/Player/AnimationPlayer", "animation": "idle"})
    ],
    "plan": [
        (
            "task_plan",
            {
                "title": "Northstar release plan",
                "steps": [
                    {
                        "id": "s1",
                        "intent": "read project.godot",
                        "tool": "workspace.read",
                        "match": {},
                    }
                ],
                "acceptance": [],
            },
        ),
        ("workspace_read", {"path": "project.godot"}),
        ("task_verify", {"results": []}),
    ],
    "scene_create": [
        (
            "scene_create",
            {
                "path": "res://agent_generated.tscn",
                "root_type": "Node3D",
                "root_name": "AgentGenerated",
                "open": False,
            },
        )
    ],
    "scene_save": [("scene_save", {})],
    # A separate tag on purpose: the post-fault read reuses the read_project
    # script, but a shared tag would also share its step cursor and the second
    # turn would answer without calling the tool at all.
    "read_project_recovered": [("workspace_read", {"path": "project.godot"})],
}

FINAL_MARKERS = {
    "read_project": "Northstar Studio",
    "search_needle": "notes.txt",
    "symbols": "take_damage",
    "scene_query": "Player",
    "diagnostics": "clean",
    "create_node": "created",
    "set_position": "position",
    "rename_node": "renamed",
    "duplicate_player": "clone",
    "reparent_clone": "moved",
    "remove_clone": "removed",
    "query_material": "material_ok",
    "query_theme": "theme_ok",
    "query_locale": "locale_ok",
    "project_query": "project_ok",
    "project_input": "input_ok",
    "animation_query": "animation_ok",
    "plan": "plan_ok",
    "scene_create": "scene_created",
    "scene_save": "saved",
    "read_project_recovered": "Northstar Studio",
}

REQUEST_COUNTS: dict[str, int] = {}
# Per-task step cursor. The mock used to infer progress from how many tool
# results were in the request, but the agent's context builder prunes tool
# messages once a turn gets big (the plan turn does: the plan JSON plus the
# verify nudge), so the count fell back and the mock replayed the same steps -
# the plan task finished with 5 tool calls where its script has 3. The mock is
# the one that chose the steps, so it can count them itself.
PROGRESS: dict[str, int] = {}
REQUEST_LOCK = threading.Lock()


def _last_tool_failed(messages: list[dict]) -> bool:
    for message in reversed(messages):
        if message.get("role") != "tool":
            continue
        content = message.get("content", "")
        text = content if isinstance(content, str) else json.dumps(content, ensure_ascii=False)
        if '"ok": false' in text or '"ok":false' in text or '"isError": true' in text:
            return True
        return False
    return False


def _task_tag(messages: list[dict]) -> str:
    """The probe tag of the current turn.

    The agent injects untagged user messages of its own (plan verify prompts,
    runtime context), and taking the *last* user message then reads the tag as
    missing and falls back to `read_project` - the plan turn finishes with
    `Northstar Studio` instead of `plan_ok`. Take the last user message that
    actually carries a tag.
    """
    tag = ""
    for message in messages:
        if not isinstance(message, dict) or message.get("role") != "user":
            continue
        match = TAG_RE.search(str(message.get("content", "")))
        if match:
            tag = match.group(1)
    return tag or "read_project"


def decide(body: dict) -> str:
    messages = body.get("messages", [])
    tag = _task_tag(messages)
    tool_count = sum(1 for message in messages if message.get("role") == "tool")
    model = str(body.get("model", ""))

    if tag == "fault_fallback":
        if model != "g78r-fallback":
            return _error("primary model unavailable")
        return _final("G78R_FALLBACK_OK")

    if tag == "fault_503":
        with REQUEST_LOCK:
            count = REQUEST_COUNTS.get(tag, 0)
            REQUEST_COUNTS[tag] = count + 1
        if count == 0:
            return _error("mock transient failure")
        return _final("G78R_RETRY_OK")

    if tag == "fault_malformed":
        with REQUEST_LOCK:
            count = REQUEST_COUNTS.get(tag, 0)
            REQUEST_COUNTS[tag] = count + 1
        if count == 0:
            return (
                _sse({"choices": [{"delta": {"role": "assistant", "content": "partial"}}]})
                + "data: {this-is-not-json}\n\n"
                + _sse("[DONE]")
            )
        return _final("G78R_MALFORMED_RECOVERED")

    if tag == "fault_unknown_tool":
        if tool_count == 0:
            return _tool_call("call_unknown", "not_a_real_tool", {})
        return _final("G78R_RECOVERED")

    steps = TASKS.get(tag)
    if steps is None:
        return _final("G78R_UNKNOWN_TASK")

    if tool_count > 0 and _last_tool_failed(messages):
        return _final(f"G78R_TOOL_FAILED:{tag}")

    with REQUEST_LOCK:
        step = PROGRESS.get(tag, 0)
        if step < len(steps):
            PROGRESS[tag] = step + 1
    if step < len(steps):
        name, args = steps[step]
        return _tool_call(f"call_dir_{tag}_{step}", name, args)
    return _final(FINAL_MARKERS.get(tag, f"{tag}_ok"))


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def do_POST(self) -> None:  # noqa: N802 - BaseHTTPRequestHandler API
        length = int(self.headers.get("Content-Length", "0"))
        raw = self.rfile.read(length)
        try:
            body = json.loads(raw.decode("utf-8"))
        except json.JSONDecodeError:
            body = {}
        data = decide(body).encode("utf-8")
        # The engine retries only on a real transient HTTP status. A JSON error
        # body delivered as HTTP 200 is not a transient transport failure, so
        # the fault mock must use 503 for the two cases it names as transient.
        status = 200
        text = data.decode("utf-8", errors="replace")
        messages = body.get("messages", []) if isinstance(body, dict) else []
        tag = _task_tag(messages) if messages else ""
        model = str(body.get("model", "")) if isinstance(body, dict) else ""
        if tag == "fault_503" and "mock transient failure" in text:
            status = 503
        elif tag == "fault_fallback" and model != "g78r-fallback":
            status = 503
        self.send_response(status)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Cache-Control", "no-cache")
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(data)
        self.wfile.flush()

    def log_message(self, _format: str, *_args: object) -> None:
        return


def _copy_project() -> tuple[Path, Path]:
    tmp = Path(tempfile.mkdtemp(prefix="g78r-release-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid"))
    return tmp, project


def _inject_big_scene(project: Path, nodes: int) -> None:
    scene = project / "main.tscn"
    text = scene.read_text(encoding="utf-8").rstrip()
    lines = [text, "", '[node name="Big" type="Node3D" parent="."]']
    for index in range(nodes):
        lines.append(f'[node name="N{index:03d}" type="Node3D" parent="Big"]')
    scene.write_text("\n".join(lines) + "\n", encoding="utf-8")


def run(exe: Path, keep: bool, timeout: float, bigscene: bool = False, nodes: int = 400) -> int:
    server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    port = int(server.server_address[1])
    tmp, project = _copy_project()
    if bigscene:
        _inject_big_scene(project, nodes)
    log_path = tmp / "g78r.log"
    started = time.perf_counter()
    try:
        cmd = [
            str(exe),
            "--editor",
            "--headless",
            "--path",
            str(project),
            "--agent-allow-danger",
            f"--g78r-endpoint=http://127.0.0.1:{port}/v1/chat/completions",
        ]
        if bigscene:
            cmd.extend(["--g78r-bigscene=1", f"--g78r-big-nodes={nodes}"])
            print(f"G78R_BIGSCENE=1 nodes={nodes}")
        completed = subprocess.run(
            cmd,
            cwd=project,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=timeout,
        )
        output = (completed.stdout or "") + "\n" + (completed.stderr or "")
        log_path.write_text(output, encoding="utf-8")
        print(f"G78R_LOG={log_path}")
        print(f"G78R_ELAPSED_SEC={time.perf_counter() - started:.1f}")
        for line in output.splitlines():
            if line.startswith(("G78R_TASK=", "G78R_FAIL=", "G78R_APPROVALS=", "G78R_FAILURES=", "G78R_RESULT=")):
                print(line)
        if completed.returncode != 0:
            print(f"G78R_RESULT=FAIL exit={completed.returncode}", file=sys.stderr)
            print(output[-12000:], file=sys.stderr)
            return 1
        if "G78R_RESULT=PASS" not in output or "G78R_FAILURES=0" not in output:
            print("G78R_RESULT=FAIL missing PASS marker", file=sys.stderr)
            print(output[-12000:], file=sys.stderr)
            return 1
        task_lines = [line for line in output.splitlines() if line.startswith("G78R_TASK=")]
        release_lines = [line for line in output.splitlines() if line.startswith("G78R_TASKS=")]
        release_tasks = int(release_lines[-1].split("=", 1)[1]) if release_lines else 0
        if release_tasks != 20:
            print(f"G78R_RESULT=FAIL release task count {release_tasks}", file=sys.stderr)
            return 1
        print(f"G78R_TASKS={release_tasks}")
        print(f"G78R_RECOVERY_TASKS={max(0, len(task_lines) - release_tasks)}")
        print(f"G78R_APPROVALS={next((line.split('=', 1)[1] for line in output.splitlines() if line.startswith('G78R_APPROVALS=')), '0')}")
        print("G78R_RESULT=PASS")
        return 0
    except subprocess.TimeoutExpired:
        print(f"G78R_RESULT=FAIL timeout after {timeout:.0f}s", file=sys.stderr)
        return 1
    finally:
        server.shutdown()
        server.server_close()
        if keep:
            print(f"G78R_PROJECT={project}")
        else:
            shutil.rmtree(tmp, ignore_errors=True)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--bigscene", action="store_true", help="inject Big/N000..N399 into main.tscn before the 20 tasks")
    parser.add_argument("--nodes", type=int, default=400, help="big-scene child count (default 400)")
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=420.0)
    args = parser.parse_args()
    if not args.exe.exists():
        print(f"G78R_ERROR=missing executable {args.exe}", file=sys.stderr)
        return 2
    if args.nodes < 1:
        print("G78R_ERROR=--nodes must be positive", file=sys.stderr)
        return 2
    return run(args.exe, args.keep, args.timeout, args.bigscene, args.nodes)


if __name__ == "__main__":
    sys.exit(main())
