# -*- coding: utf-8 -*-
"""G236 real-model check for user image input.

Requires the user's own local gateway (agent/llm settings in EditorSettings) and
does not write model configuration. Run only when that gateway is listening.
"""
from __future__ import annotations

import argparse
import re
import shutil
import struct
import sys
import tempfile
import time
import zlib
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "benchmarks"))
from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
parser.add_argument("--headless", action="store_true")
parser.add_argument("--settings-file", type=Path,
                    help="optional Godot editor_settings-*.tres; reads agent/llm/* into memory only")
args = parser.parse_args()

passed = 0
failed = 0


def check(name: str, condition: bool, detail: object = "") -> None:
    global passed, failed
    if condition:
        passed += 1
        print(f"PASS {name}")
    else:
        failed += 1
        print(f"FAIL {name} {detail}")


def red_png(path: Path, size: int = 64) -> None:
    def chunk(tag: bytes, body: bytes) -> bytes:
        return struct.pack(">I", len(body)) + tag + body + struct.pack(">I", zlib.crc32(tag + body) & 0xFFFFFFFF)

    row = b"\x00" + b"\xff\x00\x00" * size
    raw = row * size
    ihdr = struct.pack(">IIBBBBB", size, size, 8, 2, 0, 0, 0)
    path.write_bytes(
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", ihdr)
        + chunk(b"IDAT", zlib.compress(raw, 9))
        + chunk(b"IEND", b"")
    )


def wait_done(engine: V2Engine, timeout: float = 120.0) -> dict:
    deadline = time.monotonic() + timeout
    last: dict = {}
    while time.monotonic() < deadline:
        reply = engine.call("agent/ui_state", {})
        last = reply.get("result", reply) if isinstance(reply, dict) else {}
        llm = last.get("llm", {}) if isinstance(last, dict) else {}
        if isinstance(llm, dict) and llm.get("phase") in {"done", "failed"}:
            return llm
        time.sleep(0.2)
    return last.get("llm", last) if isinstance(last, dict) else last


def ui(engine: V2Engine, payload: dict) -> dict:
    reply = engine.call("agent/ui_command", payload)
    if "error" in reply:
        raise RuntimeError(f"ui_command: {reply['error']}")
    return reply["result"]


def read_llm_options(path: Path) -> dict:
    """Read agent/llm/* from a Godot editor settings file without printing values."""
    text = path.read_text(encoding="utf-8", errors="replace")
    found: dict = {}
    for line in text.splitlines():
        match = re.match(r'^agent/llm/([a-z_]+)\s*=\s*"(.*)"\s*$', line.strip())
        if match:
            found[match.group(1)] = match.group(2).replace('\\"', '"')
    options = {
        "provider": found.get("provider", "custom"),
        "api_style": found.get("api_style", "openai"),
        "endpoint": found.get("endpoint", ""),
        "model": found.get("model", ""),
        "vision_mode": "always",
        "max_steps": 4,
        "cache_enabled": False,
    }
    if found.get("api_key"):
        options["api_key"] = found["api_key"]
    return options


root = Path(tempfile.mkdtemp(prefix="g236-real-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g61-project", project,
                    ignore=shutil.ignore_patterns(".godot", "*.uid"))
    red_png(project / "g236_red.png")
    with V2Engine(exe=args.exe, project=project, token="g236real", headless=args.headless) as engine:
        print(f"EDITOR_LOG={engine.log_path}")
        state = engine.call("agent/ui_state", {})["result"]["llm"]
        if not state.get("configured", False) and args.settings_file:
            options = read_llm_options(args.settings_file)
            check("editor settings file provides endpoint and model",
                  bool(options.get("endpoint")) and bool(options.get("model")),
                  {"endpoint": options.get("endpoint", ""), "model": options.get("model", "")})
            ui(engine, {"action": "configure", "options": options})
            state = engine.call("agent/ui_state", {})["result"]["llm"]
        check("model is configured", bool(state.get("configured", False)),
              {k: state.get(k) for k in ("configured", "endpoint", "model", "status", "last_error")})
        if not state.get("configured", False):
            print("G236_REAL_RESULT=BLOCKED reason=model_not_configured")
            print("PROBE_SKIP=no model configured (real-image acceptance cannot run)")
            sys.exit(0)

        started = ui(engine, {
            "action": "ask",
            "prompt": "只根据图片回答：这张图片的主色是什么？只回答一个简体中文颜色词，不要调用任何工具。",
            "images": [{"path": "res://g236_red.png"}],
        })
        check("real ask starts", bool(started.get("ok", False)), started)
        final = wait_done(engine)
        text = str(final.get("assistant_text", ""))
        check("real image turn reaches done", final.get("phase") == "done", final)
        check("real model received exactly one user image", int(final.get("images_sent", 0)) == 1, final)
        check("real model did not call tools", int(final.get("tool_call_count", 0)) == 0, final)
        check("real model answered the image color", "红" in text or "red" in text.lower(), text)
        check("real model answered in Chinese", any("\u4e00" <= ch <= "\u9fff" for ch in text), text)
        check("real image turn has no error", not str(final.get("last_error", "")).strip(), final.get("last_error"))

        cards = engine.call("agent/ui_state", {})["result"].get("cards", [])
        user_cards = [card for card in cards if isinstance(card, dict) and card.get("role") == "user"]
        check("user history keeps text but not the image payload",
              bool(user_cards) and "image_url" not in str(user_cards[-1].get("content", "")),
              user_cards[-1] if user_cards else {})
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"G236_REAL_RESULT={'PASS' if failed == 0 else 'FAIL'} checks={passed + failed} failed={failed}")
sys.exit(0 if failed == 0 else 1)
