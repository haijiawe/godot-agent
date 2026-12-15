import os
import re
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "benchmarks"))
from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402

PROMPT = (
    "请用 Markdown 表格对比 Godot 的 Node2D、CharacterBody2D、RigidBody2D 三种节点，"
    "表格列固定为：节点、主要用途、是否受重力。只输出这个表格，再加一句结论。"
)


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

    project = Path(os.environ["TEMP"]) / "g314_ecology" / "project"
    shot_dir = Path(r"D:\godot-master\dsh2-shots")
    ok = True

    def check(label, value, expected):
        nonlocal ok
        good = value == expected
        ok = ok and good
        print(f"  {'OK  ' if good else 'FAIL'} {label}: {value!r} (expected {expected!r})")

    with V2Engine(exe=DEFAULT_EXE, project=project, token="g325table", headless=False, timeout=240.0) as engine:
        def tool(name, arguments, confirm=True):
            reply = engine.call("tools/call", {"name": name, "arguments": arguments, "confirm": confirm})
            payload = reply["result"]["structuredContent"]
            return payload.get("data", {}) if payload.get("ok") else {"error": payload.get("code")}

        def nodes(query, limit=16, visible=False):
            return tool("editor.ui_query", {"query": query, "limit": limit, "visible_only": visible}).get("nodes") or []

        def texts(query, limit=16):
            return [str(n.get("text", "")) for n in nodes(query, limit, visible=True) if str(n.get("text", ""))]

        def send(prompt):
            typed = tool("editor.ui_edit", {"action": "set_text", "target": "ChatInput", "value": prompt})
            assert str(typed.get("text", "")) == prompt, "prompt did not take"
            time.sleep(0.4)
            tool("editor.ui_act", {"action": "press", "target": "ChatSend"})

        def wait_done(label):
            deadline = time.time() + 170.0
            while time.time() < deadline:
                time.sleep(2.0)
                status = " | ".join(texts("ChatStatus", 4))
                if "Done" in status or "Failed" in status:
                    print(f"    {label}:", status[:90])
                    return status
            print(f"    {label}: timeout")

        tool("editor.ui_act", {"action": "press", "target": "ChatNewButton"})
        time.sleep(2.5)

        print("[1] markdown table turn")
        send(PROMPT)
        status = wait_done("turn 1")
        check("turn finished", "Done" in status, True)

        tool("editor.view", {"action": "screenshot", "space": "window", "save_to": "user://agent/chat-table.png"})
        time.sleep(1.2)
        shot = _app_file("chat-table.png")
        if shot.exists():
            (shot_dir / "chat-table.png").write_bytes(shot.read_bytes())
            print(f"    copied: chat-table.png {shot.stat().st_size} bytes")

        print("[2] settle the table turn behind a folded header")
        send("只回答两个字：收到")
        wait_done("turn 2")
        toggles = texts("TurnToggle", 8)
        print("    turn rows:", [t[:110] for t in toggles])
        check("turn row shows a duration", any(re.search(r" · \d+s", t) for t in toggles), True)
        copies = nodes("TurnCopy", 4)
        check("turn row exposes Copy", len(copies) >= 1, True)

        print("[3] copy grabs the whole turn")
        if copies:
            tool("editor.ui_act", {"action": "press", "target": str(copies[0].get("path", ""))})
            time.sleep(0.8)
        clip = subprocess.run(
            ["powershell", "-NoProfile", "-Command", "Get-Clipboard -Raw"],
            capture_output=True, text=True, timeout=15,
        ).stdout
        print("    clipboard head:", clip.strip()[:90].replace("\n", " / "))
        check("clipboard keeps the ask", "Node2D" in clip, True)
        check("clipboard keeps the reply", "CharacterBody2D" in clip and "RigidBody2D" in clip, True)
        check("clipboard keeps the table source", "|" in clip, True)

        print("[4] copy confirms in place")
        check("copy flips to Copied", any("Copied" in t for t in texts("TurnCopy", 4)), True)

    print("RESULT:", "PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
