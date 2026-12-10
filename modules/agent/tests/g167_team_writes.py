#!/usr/bin/env python3
"""G167 acceptance driver: each game-team job performs one real write.

The mock model asks every job for a representative write tool. The team lead
must approve each pending write. The editor probe then reads the real result
back from the scene, resources, InputMap, audio server, task store or files.
"""

from __future__ import annotations

import argparse
import copy
import json
import re
import shutil
import subprocess
import tempfile
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g167-team-writes"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")
REQUESTS: list[dict] = []
CALL_INDEX: dict[str, int] = {}
CALL_SEQ = 0

# One representative write per job. Two-step resources use a handle returned by
# the first call; the mock substitutes it into the save call.
ROLE_STEPS: dict[str, list[tuple[str, dict]]] = {
    "qa": [
        ("task.plan", {
            "title": "G167 QA write",
            "steps": [{"id": "qa", "intent": "record the QA acceptance plan"}],
            "acceptance": ["G167 QA plan exists"],
        }),
    ],
    "performance": [("logs.clear", {})],
    "release": [
        ("project.input", {
            "action": "set", "name": "g167_release",
            "events": [{"type": "key", "keycode": "Space"}], "save": True,
        }),
    ],
    "localization": [
        ("localization.mutate", {
            "operations": [{
                "kind": "message.set", "path": "res://locale/en.tres",
                "key": "G167_LOC", "value": "Localized",
            }],
        }),
    ],
    "designer": [
        ("workspace.batch", {
            "operations": [{
                "action": "write", "to": "res://g167_out/designer.txt",
                "data_base64": "ZGVzaWduZXItb2s=", "overwrite": True,
                "create_dirs": True,
            }],
        }),
    ],
    "combat": [
        ("scene.mutate", {
            "operations": [{
                "op": "create", "parent": "/root/Main",
                "type": "Node3D", "name": "G167Combat",
            }],
        }),
    ],
    "numeric": [
        ("curve.mutate", {"action": "create", "curve_type": "curve3d"}),
        ("curve.mutate", {
            "action": "save", "handle": "$HANDLE",
            "path": "res://g167_out/numeric_curve.tres", "overwrite": True,
        }),
    ],
    "level": [
        ("scene.mutate", {
            "operations": [{
                "op": "create", "parent": "/root/Main",
                "type": "Node3D", "name": "G167Level",
            }],
        }),
    ],
    "narrative": [
        ("workspace.batch", {
            "operations": [{
                "action": "write", "to": "res://g167_out/narrative.txt",
                "data_base64": "bmFycmF0aXZlLW9r", "overwrite": True,
                "create_dirs": True,
            }],
        }),
    ],
    "art": [
        ("theme.mutate", {
            "path": "res://g167_out/art_theme.tres", "create": True, "save": True,
            "operations": [{
                "kind": "color.set", "type": "Button",
                "name": "font_color", "value": "#102030ff",
            }],
        }),
    ],
    "concept": [
        ("image.mutate", {
            "action": "create", "width": 2, "height": 2,
            "format": "rgba8", "color": "#ff00ffff",
        }),
        ("image.mutate", {
            "action": "save", "handle": "$HANDLE",
            "path": "res://g167_out/concept.png", "overwrite": True,
        }),
    ],
    "model-3d": [
        ("mesh.mutate", {"action": "create"}),
        ("mesh.mutate", {
            "action": "save", "handle": "$HANDLE",
            "path": "res://g167_out/model.res", "overwrite": True,
        }),
    ],
    "environment": [
        ("scene.mutate", {
            "operations": [{
                "op": "create", "parent": "/root/Main",
                "type": "Node3D", "name": "G167Environment",
            }],
        }),
    ],
    "ui": [
        ("theme.mutate", {
            "path": "res://ui/theme.tres", "save": True,
            "operations": [{
                "kind": "color.set", "type": "Button",
                "name": "font_color", "value": "#405060ff",
            }],
        }),
    ],
    "animation": [
        ("animation.mutate", {
            "node": "/root/Main/AnimationPlayer", "animation": "G167Clip",
            "operations": [{"op": "create", "length": 1.0}],
        }),
    ],
    "vfx": [
        ("particles.mutate", {
            "operations": [{
                "node": "/root/Main/Sparks", "properties": {"emitting": True},
            }],
        }),
    ],
    "tech-art": [
        ("material.mutate", {
            "action": "create", "type": "StandardMaterial3D",
            "path": "res://g167_out/ta_material.tres", "save": True,
        }),
    ],
    "audio": [
        ("audio.mutate", {
            "operations": [{"op": "bus.create", "name": "G167Audio"}],
        }),
    ],
    "program-lead": [
        ("workspace.batch", {
            "operations": [{
                "action": "write", "to": "res://g167_out/program.txt",
                "data_base64": "cHJvZ3JhbS1vaw==", "overwrite": True,
                "create_dirs": True,
            }],
        }),
    ],
    "godot": [
        ("script.run", {
            "path": "res://g167_write.gd", "method": "write_godot",
        }),
    ],
    "engine-dev": [
        ("project.input", {
            "action": "set", "name": "g167_engine",
            "events": [{"type": "key", "keycode": "Space"}], "save": True,
        }),
    ],
    "server": [
        ("workspace.batch", {
            "operations": [{
                "action": "write", "to": "res://g167_out/server.txt",
                "data_base64": "c2VydmVyLW9r", "overwrite": True,
                "create_dirs": True,
            }],
        }),
    ],
}

BATCHES = [
    ["qa", "performance", "release", "localization"],
    ["designer", "combat", "numeric", "level"],
    ["narrative", "art", "concept", "model-3d"],
    ["environment", "ui", "animation", "vfx"],
    ["tech-art", "audio", "program-lead", "godot"],
    ["engine-dev", "server"],
]

ROLE_LABELS = {
    "qa": "测试（QA）",
    "performance": "性能与兼容性测试",
    "release": "构建与发布",
    "localization": "本地化",
    "designer": "主策划",
    "combat": "战斗策划",
    "numeric": "数值策划",
    "level": "关卡策划",
    "narrative": "文案策划",
    "art": "主美术",
    "concept": "原画（概念设计）",
    "model-3d": "3D 角色",
    "environment": "3D 场景与地编",
    "ui": "UI 与 UX 设计",
    "animation": "动画",
    "vfx": "特效（VFX）",
    "tech-art": "技术美术（TA）",
    "audio": "音频设计",
    "program-lead": "主程序",
    "godot": "Godot 游戏开发",
    "engine-dev": "引擎与图形渲染开发",
    "server": "服务端开发",
}


def _sse(payload: dict | str) -> str:
    body = payload if isinstance(payload, str) else json.dumps(payload, ensure_ascii=False)
    return f"data: {body}\n\n"


def _final(text: str) -> str:
    return (
        _sse({"choices": [{"delta": {"role": "assistant", "content": text}}]})
        + _sse({"choices": [{"delta": {}, "finish_reason": "stop"}]})
        + _sse({"choices": [], "usage": {"prompt_tokens": 100, "completion_tokens": 20}})
        + _sse("[DONE]")
    )


def _tool_response(call_id: str, name: str, args: dict) -> str:
    call = {
        "choices": [{
            "delta": {
                "tool_calls": [{
                    "index": 0,
                    "id": call_id,
                    "type": "function",
                    "function": {
                        "name": name.replace(".", "_"),
                        "arguments": json.dumps(args, ensure_ascii=False),
                    },
                }]
            }
        }]
    }
    return (
        _sse({"choices": [{"delta": {"role": "assistant"}}]})
        + _sse(call)
        + _sse({"choices": [{"delta": {}, "finish_reason": "tool_calls"}]})
        + _sse({"choices": [], "usage": {"prompt_tokens": 100, "completion_tokens": 10}})
        + _sse("[DONE]")
    )


def _last_user(messages: list[dict]) -> str:
    text = ""
    for message in messages:
        if message.get("role") == "user":
            text = str(message.get("content", ""))
    return text


def _last_tool_content(messages: list[dict]) -> object:
    for message in reversed(messages):
        if message.get("role") == "tool":
            content = str(message.get("content", ""))
            try:
                return json.loads(content)
            except json.JSONDecodeError:
                match = re.search(r'"handle"\s*:\s*(\d+)', content)
                if match:
                    return {"handle": int(match.group(1))}
                return content
    return None


def _find_key(value: object, key: str) -> object:
    if isinstance(value, dict):
        if key in value:
            return value[key]
        for item in value.values():
            found = _find_key(item, key)
            if found is not None:
                return found
    elif isinstance(value, list):
        for item in value:
            found = _find_key(item, key)
            if found is not None:
                return found
    return None


def _replace_handle(value: object, handle: object) -> object:
    if isinstance(value, dict):
        return {key: _replace_handle(item, handle) for key, item in value.items()}
    if isinstance(value, list):
        return [_replace_handle(item, handle) for item in value]
    if value == "$HANDLE":
        return handle
    return value


class _Handler(BaseHTTPRequestHandler):
    def do_POST(self) -> None:  # noqa: N802
        global CALL_SEQ
        length = int(self.headers.get("Content-Length", "0"))
        body = json.loads(self.rfile.read(length) or b"{}")
        REQUESTS.append(body)
        messages = body.get("messages", [])
        prompt = _last_user(messages)
        role = ""
        for candidate in ROLE_STEPS:
            tag = "G167_" + candidate.upper().replace("-", "_")
            if tag in prompt:
                role = candidate
                break
        CALL_SEQ += 1
        if role == "":
            payload = _final("g167_unexpected_prompt")
        else:
            index = CALL_INDEX.get(role, 0)
            CALL_INDEX[role] = index + 1
            steps = ROLE_STEPS[role]
            if index < len(steps):
                tool, args = steps[index]
                args = copy.deepcopy(args)
                if "$HANDLE" in json.dumps(args):
                    args = _replace_handle(args, _find_key(_last_tool_content(messages), "handle"))
                payload = _tool_response(f"call_g167_{role}_{CALL_SEQ}", tool, args)
            else:
                payload = _final(f"{role}_report")
        encoded = payload.encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Content-Length", str(len(encoded)))
        self.end_headers()
        self.wfile.write(encoded)

    def log_message(self, *args: object) -> None:
        pass


def required() -> list[str]:
    names = [
        "host_present", "policy_game_preset", "policy_role_count",
        "session_present", "chat_present", "set_orchestrator",
        "roster_member_count", "scene_opened", "mock_endpoint",
        "mock_llm_configured", "all_children_done", "all_writes_approved",
        "all_pending_tools", "all_recent_tools_ok",
    ]
    for role in ROLE_STEPS:
        names.extend([
            f"spawn_{role}_ok",
            f"child_{role}_id",
            f"child_{role}_write_enabled",
            f"child_{role}_pending",
            f"child_{role}_approved",
            f"child_{role}_done",
            f"child_{role}_recent_ok",
            f"verify_{role}",
        ])
    return names


def run(exe: Path, keep: bool, timeout: float) -> None:
    tmp = Path(tempfile.mkdtemp(prefix="g167-team-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid", "*.import"))
    server = ThreadingHTTPServer(("127.0.0.1", 0), _Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    REQUESTS.clear()
    CALL_INDEX.clear()
    endpoint = f"http://127.0.0.1:{server.server_address[1]}/v1/chat/completions"
    try:
        cmd = [
            str(exe), "--editor", "--headless", "--path", str(project),
            "--agent-allow-danger", f"--g167-endpoint={endpoint}",
        ]
        log_path = tmp / "g167.log"
        with log_path.open("w", encoding="utf-8", errors="replace") as log_file:
            completed = subprocess.run(
                cmd, cwd=project, stdout=log_file, stderr=subprocess.STDOUT,
                timeout=timeout,
            )
        output = log_path.read_text(encoding="utf-8", errors="replace")
        if completed.returncode != 0:
            highlights = [
                line for line in output.splitlines()
                if line.startswith(("G167_FAIL=", "G167_CHECKS=", "G167_FAILURES=", "G167_RESULT="))
            ]
            raise RuntimeError(
                f"editor exited {completed.returncode}\n" + "\n".join(highlights[-160:])
            )
        if "G167_RESULT=PASS" not in output or "G167_FAILURES=0" not in output:
            raise RuntimeError(f"G167 probe did not pass\n{output[-30000:]}")
        names = required()
        missing = [name for name in names if f"G167_PASS={name}" not in output]
        if missing:
            raise RuntimeError(f"missing G167_PASS entries: {missing}\n{output[-30000:]}")
        expected_requests = sum(len(steps) for steps in ROLE_STEPS.values())
        if len(REQUESTS) < expected_requests:
            raise RuntimeError(f"mock LLM saw only {len(REQUESTS)} requests\n{output[-30000:]}")
        for role in ROLE_STEPS:
            if CALL_INDEX.get(role, 0) <= len(ROLE_STEPS[role]):
                raise RuntimeError(f"mock LLM did not finish role {role}: {CALL_INDEX.get(role)}")
        print(f"G167_MOCK_REQUESTS={len(REQUESTS)}")
        print(f"G167_LOG={log_path}")
        print(f"G167_CHECKS={len(names)}")
        if keep:
            print(f"G167_PROJECT={project}")
        else:
            shutil.rmtree(tmp, ignore_errors=True)
    except Exception:
        print(f"G167_TMP={tmp}")
        raise
    finally:
        server.shutdown()
        server.server_close()
        thread.join(timeout=2)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=300.0)
    args = parser.parse_args()
    run(args.exe, args.keep, args.timeout)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
