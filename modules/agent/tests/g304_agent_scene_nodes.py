"""G304: the agent must build the game as scene nodes, not as runtime code.

This is the end-to-end counterpart to G303. G303 proves the editor reloads a
written .tscn and selects mutated nodes; G304 proves the model actually chooses
that path when the contract asks for structure instead of only behavior.

A contract that names required nodes is the forcing function: run-time
add_child() cannot satisfy it, so a passing run means the scene tree the user
opens really contains the game.
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "benchmarks"))

from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402

PROJECT_TEXT = """config_version=5

[application]

config/name="G304 Nodes"
run/main_scene="res://main.tscn"

[display]

window/size/viewport_width=960
window/size/viewport_height=540
"""

CONTRACT = {
    "files": ["main.tscn"],
    "main_scene": "res://main.tscn",
    "nodes": ["Main/Player", "Main/Hud"],
}

PROMPT = (
    "在 res://main.tscn 里做一个能玩的极简关卡，硬要求：节点必须真实存在于场景文件里。"
    "1) 先创建 res://main.tscn，根节点 Main(Node2D)；"
    '2) 全部对象用 scene.mutate 建节点：Player(ColorRect)、Hud(Label)、Ball(ColorRect)，parent 用 "."；'
    "3) 不要把这些对象写在 _ready() 里 add_child，也不要用 workspace.write 手写 .tscn 来绕过 scene.mutate；"
    "4) 写一个 main.gd 只负责移动 Player，挂到 Main 上；"
    "5) 最后调 project.acceptance action=check，必须 ok=true 才结束。"
    "做完用中文一句话说明场景里有哪些节点。"
)


def _relay_reachable(endpoint: str) -> bool:
    import socket
    import urllib.parse

    parsed = urllib.parse.urlparse(endpoint)
    host = parsed.hostname or "127.0.0.1"
    port = parsed.port or (443 if parsed.scheme == "https" else 80)
    try:
        with socket.create_connection((host, port), timeout=3.0):
            return True
    except OSError:
        return False


def ui(engine: V2Engine, payload: dict) -> dict:
    reply = engine.call("agent/ui_command", payload)
    if "error" in reply:
        raise RuntimeError(f"ui_command failed: {reply['error']}")
    return reply["result"]


def state(engine: V2Engine) -> dict:
    reply = engine.call("agent/ui_state", {})
    if "error" in reply:
        raise RuntimeError(f"ui_state failed: {reply['error']}")
    return reply["result"]


def tool(engine: V2Engine, name: str, arguments: dict) -> dict:
    reply = engine.call("tools/call", {"name": name, "arguments": arguments})
    if "error" in reply:
        return {"ok": False, "code": "rpc_error", "message": str(reply["error"])}
    return reply["result"]["structuredContent"]


def wait_done(engine: V2Engine, timeout: float) -> dict:
    import time

    deadline = time.monotonic() + timeout
    last: dict = {}
    while time.monotonic() < deadline:
        current = state(engine)
        last = current.get("llm", {}) if isinstance(current, dict) else {}
        if not isinstance(last, dict):
            last = {}
        pending = last.get("pending_approval", {})
        if pending:
            ui(engine, {"action": "approve", "chat_id": last.get("chat_id", ""), "remember": False})
            time.sleep(0.2)
            continue
        if str(last.get("phase", "")) in {"done", "failed"}:
            return last
        time.sleep(1.0)
    last["_timeout"] = True
    return last


def scene_nodes(tscn: Path) -> list[str]:
    names: list[str] = []
    for line in tscn.read_text(encoding="utf-8", errors="replace").splitlines():
        line = line.strip()
        if line.startswith('[node name="'):
            names.append(line.split('"')[1])
    return names


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--endpoint", default="http://127.0.0.1:3425/v1/chat/completions")
    parser.add_argument("--key", default=os.environ.get("REAL_MODEL_API_KEY", "magpie"))
    parser.add_argument("--model", default="auto/deepseek-v4.1-flash")
    parser.add_argument("--max-steps", type=int, default=40)
    parser.add_argument("--timeout", type=float, default=420.0)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument(
        "--project-dir", type=Path, default=None, help="build here instead of a temp dir so the editor can be left open"
    )
    args = parser.parse_args()
    if not _relay_reachable(args.endpoint):
        print(f"PROBE_SKIP=no model relay at {args.endpoint}")
        return 0

    root = None
    if args.project_dir is not None:
        project = args.project_dir
        if project.exists() and any(project.iterdir()):
            print(f"ERROR not empty: {project}", flush=True)
            return 2
        project.mkdir(parents=True, exist_ok=True)
    else:
        root = Path(tempfile.mkdtemp(prefix="g304-nodes-"))
        project = root / "project"
        project.mkdir(parents=True)

    checks: list[tuple[str, bool, object]] = []
    try:
        (project / "project.godot").write_text(PROJECT_TEXT, encoding="utf-8")
        (project / ".agent").mkdir(exist_ok=True)
        (project / ".agent" / "acceptance.json").write_text(
            json.dumps(CONTRACT, ensure_ascii=False, indent=2), encoding="utf-8"
        )

        with V2Engine(exe=args.exe, project=project, token="g304", headless=False, timeout=90.0) as engine:
            print(f"EDITOR_LOG={engine.log_path}", flush=True)
            configured = ui(
                engine,
                {
                    "action": "configure",
                    "options": {
                        "endpoint": args.endpoint,
                        "model": args.model,
                        "api_key": args.key,
                        "api_style": "openai",
                        "vision_mode": "always",
                        "max_steps": args.max_steps,
                        "max_tokens": 16384,
                        "context_tokens": 65536,
                        "max_images_per_step": 2,
                        "max_images_per_turn": 16,
                        "auto_continue": True,
                        "timeout_sec": 300,
                    },
                },
            )
            checks.append(("configure", bool(configured.get("ok", False)), configured))
            started = ui(engine, {"action": "ask", "prompt": PROMPT})
            checks.append(("ask", bool(started.get("ok", False)), started))
            final = wait_done(engine, args.timeout)
            checks.append((
                "model_finished",
                str(final.get("phase", "")) == "done",
                {"phase": final.get("phase"), "steps": final.get("step_count")},
            ))

            tscn = project / "main.tscn"
            names = scene_nodes(tscn) if tscn.exists() else []
            checks.append(("scene_has_nodes", ("Player" in names and "Hud" in names), names))

            check_result = tool(engine, "project.acceptance", {"action": "check"})
            checks.append(("acceptance_ok", check_result.get("ok") is True, check_result.get("data", {})))

            capture = tool(
                engine, "editor.view", {"action": "screenshot", "space": "window", "save_to": "user://agent/g304.png"}
            )
            shot = Path(os.environ["APPDATA"]) / "Godot" / "app_userdata" / "G304 Nodes" / "agent" / "g304.png"
            ok_shot = shot.exists() and shot.stat().st_size > 4000
            checks.append((
                "viewport_renders",
                ok_shot,
                {"bytes": shot.stat().st_size if shot.exists() else 0, "ok": capture.get("ok")},
            ))
            if args.keep or args.project_dir is not None:
                print(f"PROJECT={project}", flush=True)
                print(f"SHOT={shot}", flush=True)
                input("press enter to close the editor ") if os.environ.get("G304_HOLD") else None
    finally:
        if root is not None and not args.keep:
            shutil.rmtree(root, ignore_errors=True)

    passed = 0
    for name, ok, detail in checks:
        print(f"{'PASS' if ok else 'FAIL'} {name}: {json.dumps(detail, ensure_ascii=False, default=str)[:260]}")
        passed += 1 if ok else 0
    print(f"{passed}/{len(checks)} PASS")
    return 0 if passed == len(checks) else 1


if __name__ == "__main__":
    raise SystemExit(main())
