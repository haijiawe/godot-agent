#!/usr/bin/env python3
"""G269 acceptance: one team task goes from catalog to a running playable slice.

Unlike G161/G167, this driver does not ask each job for an isolated write. It
asks the real `agent.team` surface for a small vertical slice, waits for the
godot member's `workspace.batch` approval, then asks qa to run the slice. The
probe reads the files, instantiates the scene, and starts a fresh game process
to assert the coin/HUD state independently of the members' reports.
"""

from __future__ import annotations

import argparse
import base64
import json
import shutil
import subprocess
import tempfile
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g269-team-task"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")
REQUESTS: list[dict] = []
CALL_INDEX: dict[str, int] = {}
CALL_SEQ = 0

MAIN_TSCN = """[gd_scene load_steps=4 format=3]

[ext_resource type="Script" path="res://vertical/main.gd" id="1_main"]
[ext_resource type="Script" path="res://vertical/player.gd" id="2_player"]
[ext_resource type="Script" path="res://vertical/coin.gd" id="3_coin"]

[node name="Main" type="Node2D"]
script = ExtResource("1_main")

[node name="Player" type="CharacterBody2D" parent="."]
position = Vector2(64, 64)
script = ExtResource("2_player")

[node name="Coin" type="Area2D" parent="."]
position = Vector2(96, 64)
script = ExtResource("3_coin")

[node name="HUD" type="Label" parent="."]
offset_left = 16.0
offset_top = 16.0
text = "Coins: 0"
"""

MAIN_GD = """extends Node2D

var player
var coin
var hud: Label


func _ready() -> void:
	player = get_node("Player")
	coin = get_node("Coin")
	hud = get_node("HUD")
	player.coin_collected.connect(_on_coin_collected)
	coin.picked.connect(_on_coin_picked)
	hud.text = "Coins: 0"
	_register_commands()
	print("G269_READY")


func _register_commands() -> void:
	if not Engine.has_singleton("AgentHost"):
		return
	var host = Engine.get_singleton("AgentHost")
	host.register_command("g269_collect", {"args": {}}, Callable(self, "_cmd_collect"))
	host.register_command("g269_state", {"args": {}}, Callable(self, "_cmd_state"))


func _on_coin_picked() -> void:
	player.collect_coin()


func _on_coin_collected(count: int) -> void:
	hud.text = "Coins: %d" % count


func _cmd_collect(_args: Dictionary) -> Dictionary:
	if is_instance_valid(coin) and not coin.is_queued_for_deletion():
		coin.pick()
	return _cmd_state({})


func _cmd_state(_args: Dictionary) -> Dictionary:
	var alive := is_instance_valid(coin)
	if alive and coin.is_queued_for_deletion():
		alive = false
	return {"coins": int(player.coins), "hud": String(hud.text), "coin_alive": alive}
"""

PLAYER_GD = """extends CharacterBody2D

signal coin_collected(count: int)

const SPEED := 180.0
var coins := 0


func _physics_process(_delta: float) -> void:
	var direction := Input.get_vector("ui_left", "ui_right", "ui_up", "ui_down")
	velocity = direction * SPEED
	move_and_slide()


func collect_coin() -> int:
	coins += 1
	coin_collected.emit(coins)
	return coins
"""

COIN_GD = """extends Area2D

signal picked


func pick() -> void:
	picked.emit()
	queue_free()
"""

FILES = {
    "res://vertical/main.tscn": MAIN_TSCN,
    "res://vertical/main.gd": MAIN_GD,
    "res://vertical/player.gd": PLAYER_GD,
    "res://vertical/coin.gd": COIN_GD,
}

PLAYTEST_STEPS = [
    {"type": "wait", "mode": "frames", "frames": 3},
    {"type": "command", "command": "g269_collect"},
    {
        "type": "command", "command": "g269_state",
        "expect": {"coins": 1, "hud": "Coins: 1", "coin_alive": False},
    },
]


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


def _write_ops() -> list[dict]:
    operations = []
    for path, text in FILES.items():
        operations.append({
            "action": "write",
            "to": path,
            "data_base64": base64.b64encode(text.encode("utf-8")).decode("ascii"),
            "overwrite": True,
            "create_dirs": True,
        })
    return operations


class _Handler(BaseHTTPRequestHandler):
    def do_POST(self) -> None:  # noqa: N802
        global CALL_SEQ
        length = int(self.headers.get("Content-Length", "0"))
        body = json.loads(self.rfile.read(length) or b"{}")
        REQUESTS.append(body)
        messages = body.get("messages", [])
        prompt = _last_user(messages)
        has_tool_result = any(message.get("role") == "tool" for message in messages)
        role = ""
        if "G269_GODOT" in prompt:
            role = "godot"
        elif "G269_QA" in prompt:
            role = "qa"
        if role:
            CALL_INDEX[role] = CALL_INDEX.get(role, 0) + 1

        CALL_SEQ += 1
        if role == "godot":
            if not has_tool_result:
                payload = _tool_response(
                    f"call_g269_godot_{CALL_SEQ}", "workspace_batch",
                    {"operations": _write_ops()},
                )
            else:
                payload = _final("G269_GODOT_DONE")
        elif role == "qa":
            if not has_tool_result:
                payload = _tool_response(
                    f"call_g269_qa_{CALL_SEQ}", "playtest_run",
                    {
                        "scene": "res://vertical/main.tscn",
                        "ready_marker": "G269_READY",
                        "timeout_ms": 30000,
                        "steps": PLAYTEST_STEPS,
                        "stop": True,
                    },
                )
            else:
                payload = _final("G269_QA_PASS")
        else:
            payload = _final("g269_unexpected_prompt")

        encoded = payload.encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Content-Length", str(len(encoded)))
        self.end_headers()
        self.wfile.write(encoded)

    def log_message(self, *args: object) -> None:
        pass


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=300.0)
    args = parser.parse_args()

    if not args.exe.exists():
        print(f"G269_ERROR=missing executable {args.exe}", flush=True)
        return 2
    if not FIXTURE.is_dir():
        print(f"G269_ERROR=missing fixture {FIXTURE}", flush=True)
        return 2

    tmp = Path(tempfile.mkdtemp(prefix="g269-team-task-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid"))
    server = ThreadingHTTPServer(("127.0.0.1", 0), _Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    REQUESTS.clear()
    CALL_INDEX.clear()
    endpoint = f"http://127.0.0.1:{server.server_address[1]}/v1/chat/completions"
    try:
        cmd = [
            str(args.exe), "--editor", "--headless", "--path", str(project),
            "--agent-allow-danger", f"--g269-endpoint={endpoint}",
        ]
        log_path = tmp / "g269.log"
        with log_path.open("w", encoding="utf-8", errors="replace") as log_file:
            completed = subprocess.run(
                cmd, cwd=project, stdout=log_file, stderr=subprocess.STDOUT,
                timeout=args.timeout,
            )
        output = log_path.read_text(encoding="utf-8", errors="replace")
        highlights = [
            line for line in output.splitlines()
            if line.startswith(("G269_FAIL=", "G269_TOOL_FAIL=", "G269_CHECKS=",
                                 "G269_FAILURES=", "G269_RESULT="))
        ]
        print(f"G269_LOG={log_path}")
        for line in highlights:
            print(line)
        if completed.returncode != 0:
            print(f"G269_ERROR=editor exited {completed.returncode}", flush=True)
            print(output[-30000:])
            return 1
        if "G269_RESULT=PASS" not in output or "G269_FAILURES=0" not in output:
            print("G269_ERROR=probe did not pass", flush=True)
            print(output[-30000:])
            return 1
        if len(REQUESTS) < 4:
            print(f"G269_ERROR=mock saw only {len(REQUESTS)} requests", flush=True)
            return 1
        if CALL_INDEX.get("godot", 0) < 2 or CALL_INDEX.get("qa", 0) < 2:
            print(f"G269_ERROR=roles did not finish: {CALL_INDEX}", flush=True)
            return 1
        print(f"G269_MOCK_REQUESTS={len(REQUESTS)}")
        if args.keep:
            print(f"G269_PROJECT={project}")
        return 0
    finally:
        server.shutdown()
        server.server_close()
        thread.join(timeout=2)
        if not args.keep:
            shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main())
