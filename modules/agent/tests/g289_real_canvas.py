#!/usr/bin/env python3
"""G289 real-model acceptance for the canvas.* tool family.

The model gets a real layered canvas and must use canvas.create/edit/inspect/
export (not image.mutate, not workspace.write) to produce a 128x128 slime icon
with Chinese text. The probe independently reloads the exported PNG and checks
the body color plus ink in the text-only band.
"""

from __future__ import annotations

import argparse
import os
import shutil
import struct
import sys
import tempfile
import time
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "benchmarks"))
from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402

PROMPT = """请用 canvas.create / canvas.edit / canvas.inspect / canvas.export 画一个 128×128 的绿色史莱姆图标，保存到 res://art/canvas_slime.png。

要求：
1. canvas.create 建 128×128 透明画布；
2. 先 add_layer 一个名为“主体”的图层，用 shape ellipse 画身体，绿色 #67c95a，深绿 #1f5a24 描边；
3. 用 shape ellipse 画两只白眼球和两个黑瞳孔；
4. 用 stroke 画一条微笑；
5. 再 add_layer 一个名为“文字”的图层，用 action=text 写中文“史莱姆”，放在画布顶部（y 小于 24），字号 18，深绿色 #1f5a24；
6. 用 canvas.inspect preview 看效果，画坏了用 canvas.edit undo；
7. 最后 canvas.export 到 res://art/canvas_slime.png，overwrite=true。

坐标是像素，左上角 (0,0)，x 向右、y 向下，所有点必须在 0..127。不要用 image.mutate，也不要用 workspace.write 写图片。完成后用中文回复“画好了”并给出文件路径。"""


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
        raise RuntimeError(f"ui_command failed: {reply['error']} payload={payload}")
    return reply["result"]


def state(engine: V2Engine) -> dict:
    reply = engine.call("agent/ui_state", {})
    if "error" in reply:
        raise RuntimeError(f"ui_state failed: {reply['error']}")
    return reply["result"]


def wait_done(engine: V2Engine, timeout: float) -> dict:
    deadline = time.monotonic() + timeout
    last: dict = {}
    approved = 0
    while time.monotonic() < deadline:
        current = state(engine)
        last = current.get("llm", {}) if isinstance(current, dict) else {}
        if not isinstance(last, dict):
            last = {}
        pending = last.get("pending_approval", {})
        if pending:
            tool = str(pending.get("tool", "?"))
            print(f"APPROVE {tool}", flush=True)
            ui(engine, {"action": "approve", "chat_id": last.get("chat_id", ""), "remember": False})
            approved += 1
            time.sleep(0.2)
            continue
        phase = str(last.get("phase", ""))
        if phase in {"done", "failed"} or str(last.get("status", "")) in {"done", "failed", "max_steps"}:
            last["_approved"] = approved
            return last
        time.sleep(0.25)
    last["_approved"] = approved
    last["_timeout"] = True
    return last


def png_size(path: Path) -> tuple[int, int]:
    raw = path.read_bytes()
    if not raw.startswith(b"\x89PNG\r\n\x1a\n") or len(raw) < 24:
        return 0, 0
    return struct.unpack(">II", raw[16:24])


def tool_data(engine: V2Engine, name: str, arguments: dict) -> dict:
    reply = engine.call("tools/call", {"name": name, "arguments": arguments})
    return reply.get("result", {}).get("structuredContent", {})


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--endpoint", default="http://127.0.0.1:3425/v1/chat/completions")
    parser.add_argument("--key", default=os.environ.get("REAL_MODEL_API_KEY", "test"))
    parser.add_argument("--model", default="trae-cn/deepseek-v4.1-flash-max")
    parser.add_argument("--timeout", type=float, default=300.0)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--out", type=Path, default=None)
    args = parser.parse_args()
    if not _relay_reachable(args.endpoint):
        print(f"PROBE_SKIP=no model relay at {args.endpoint}")
        return 0

    root = Path(tempfile.mkdtemp(prefix="g289-real-canvas-"))
    project = root / "project"
    try:
        shutil.copytree(
            REPO / "tests" / "fixtures" / "g76-project", project, ignore=shutil.ignore_patterns(".godot", "*.uid")
        )
        (project / "art").mkdir()
        with V2Engine(exe=args.exe, project=project, token="g289realcanvas", headless=True, timeout=60.0) as engine:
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
                        "max_steps": 28,
                        "max_tokens": 16384,
                        "context_tokens": 32768,
                        "max_images_per_step": 2,
                        "max_images_per_turn": 14,
                        "auto_continue": True,
                    },
                },
            )
            print(f"CONFIGURE_OK={bool(configured.get('ok', False))}", flush=True)
            started = ui(engine, {"action": "ask", "prompt": PROMPT})
            print(f"ASK_OK={bool(started.get('ok', False))}", flush=True)
            final = wait_done(engine, args.timeout)
            print(f"PHASE={final.get('phase', '')} STATUS={final.get('status', '')}", flush=True)
            print(f"STEPS={final.get('step_count', -1)} TOOL_CALLS={final.get('tool_call_count', -1)}", flush=True)
            print(f"IMAGES_SENT={final.get('images_sent', -1)} APPROVALS={final.get('_approved', 0)}", flush=True)
            print(f"ASSISTANT={str(final.get('assistant_text', ''))[:500]}", flush=True)
            calls = final.get("recent_tool_calls", [])
            if isinstance(calls, list):
                for call in calls[-40:]:
                    if isinstance(call, dict):
                        print(f"CALL {call.get('name', '?')} ok={call.get('ok', '?')}", flush=True)

            output = (
                Path(args.out)
                if args.out is not None
                else (REPO / "docs" / "evidence" / "g289" / "g289-agent-canvas.png")
            )
            output.parent.mkdir(parents=True, exist_ok=True)
            saved = project / "art" / "canvas_slime.png"
            if not saved.exists():
                print(f"FAIL saved_png_missing {saved}", flush=True)
                return 1
            width, height = png_size(saved)
            size = saved.stat().st_size
            print(f"SAVED={saved} bytes={size} size={width}x{height}", flush=True)
            if (width, height) != (128, 128) or size < 500:
                print("FAIL saved_png_invalid", flush=True)
                return 1
            shutil.copyfile(saved, output)
            print(f"EVIDENCE={output}", flush=True)

            loaded = tool_data(engine, "image.mutate", {"action": "load", "path": "res://art/canvas_slime.png"})
            loaded_handle = loaded.get("data", {}).get("handle", 0)
            if not loaded.get("ok") or not isinstance(loaded_handle, int) or loaded_handle <= 0:
                print(f"FAIL reload_png {loaded}", flush=True)
                return 1
            center = tool_data(
                engine,
                "image.mutate",
                {
                    "action": "get",
                    "handle": loaded_handle,
                    "region": {"x": 64, "y": 64, "width": 1, "height": 1},
                },
            )
            pixels = center.get("data", {}).get("pixels", [])
            center_hex = str(pixels[0].get("color", {}).get("hex", "")).lower() if pixels else ""
            print(f"CENTER={center_hex}", flush=True)
            if not center_hex.startswith("#67c95a"):
                print("FAIL center_not_body_green", flush=True)
                return 1

            text_band = tool_data(
                engine,
                "image.mutate",
                {
                    "action": "get",
                    "handle": loaded_handle,
                    "region": {"x": 0, "y": 0, "width": 64, "height": 22},
                },
            )
            text_pixels = text_band.get("data", {}).get("pixels", [])
            ink = 0
            for pixel in text_pixels:
                rgba = pixel.get("color", {}).get("rgba") or []
                if len(rgba) == 4 and float(rgba[3]) > 0:
                    ink += 1
            print(f"TEXT_BAND_INK={ink}", flush=True)
            if ink < 10:
                print("FAIL missing_chinese_text", flush=True)
                return 1

            if final.get("phase") != "done":
                print("FAIL llm_not_done", flush=True)
                return 1
            print("G289_REAL_CANVAS=PASS", flush=True)
            return 0
    finally:
        if args.keep:
            print(f"PROJECT={project}", flush=True)
        else:
            shutil.rmtree(root, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main())
