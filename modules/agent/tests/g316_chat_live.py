"""g316: type into the real composer, press Enter, and capture the reply.

This drives the dock itself (focus + text + Enter) instead of the external
RPC channel, so the message bubbles and the streaming reply are exercised
through the same code a user touches.
"""
import os
import shutil
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent / "benchmarks"))

from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402


def _app_file(name: str) -> Path:
    base = Path(os.environ["APPDATA"]) / "Godot" / "app_userdata"
    direct = base / "G314 Ecology" / "agent" / name
    if direct.exists():
        return direct
    matches = sorted(base.glob(f"*/agent/{name}"), key=lambda item: item.stat().st_mtime)
    return matches[-1] if matches else direct


def main() -> int:
    from harness import live_endpoint_problem

    problem = live_endpoint_problem()
    if problem:
        print(f"PROBE_SKIP={problem}")
        return 0

    project = os.path.join(os.environ.get("TEMP") or ".", "g314_ecology", "project")
    shot_dir = Path(r"D:\godot-master\dsh2-shots")
    prompt = os.environ.get("G316_PROMPT", "用一句话说明你能在这个项目里帮我做什么")
    ok = True

    def check(label, value, expected):
        nonlocal ok
        good = value == expected
        ok = ok and good
        print(f"  {'OK  ' if good else 'FAIL'} {label}: {value!r} (expected {expected!r})")

    with V2Engine(exe=DEFAULT_EXE, project=project, token="g316live", headless=False, timeout=150.0) as engine:
        def tool(name, arguments, confirm=True, dry_run=False):
            reply = engine.call("tools/call", {"name": name, "arguments": arguments, "confirm": confirm, "dry_run": dry_run})
            payload = reply["result"]["structuredContent"]
            return payload.get("data", {}) if payload.get("ok") else {"error": payload.get("code"), "message": payload.get("message")}

        print("[1] locate composer")
        q = tool("editor.ui_query", {"query": "ChatInput", "limit": 50})
        nodes = q.get("nodes") or []
        names = [n.get("name") for n in nodes]
        print("    composer candidates:", names)
        check("composer found", len(names) > 0, True)

        print("[2] focus + type")
        focus = tool("editor.ui_edit", {"action": "focus", "target": "ChatInput"})
        print("    focus:", focus.get("error") or "ok")
        typed = tool("editor.ui_edit", {"action": "set_text", "target": "ChatInput", "value": prompt})
        print("    set_text:", typed.get("error") or "ok", "text:", typed.get("text"))
        check("typed text", str(typed.get("text", "")).strip(), prompt)

        print("[3] press Enter inside the composer")
        send = tool("editor.ui_act", {"action": "key", "value": "Enter", "target": "ChatInput"})
        print("    key:", send.get("error") or "ok")
        time.sleep(42.0)
        print("    key:", send.get("error") or "ok")
        time.sleep(26.0)

        print("[4] inspect cards")
        cards = tool("editor.ui_query", {"query": "ChatCards", "limit": 20})
        found = cards.get("nodes") or []
        print("    ChatCards nodes:", [(n.get("name"), n.get("children_count")) for n in found])
        composer = tool("editor.ui_query", {"query": "ChatInput", "limit": 5})
        print("    composer after send:", [(n.get("name"), n.get("text")) for n in (composer.get("nodes") or [])])
        status = tool("editor.ui_query", {"query": "chat_status", "limit": 20})
        print("    status:", [(n.get("name"), n.get("text")) for n in (status.get("nodes") or [])])

        print("[5] screenshot")
        shot = tool("editor.view", {"action": "screenshot", "space": "window", "save_to": "user://agent/chat-live.png"})
        src = _app_file("chat-live.png")
        if src.exists():
            dst = shot_dir / "chat-live.png"
            shutil.copy2(src, dst)
            print("    copied:", dst.stat().st_size, "bytes")
        else:
            print("    missing screenshot")
            ok = False

    print("RESULT:", "PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
