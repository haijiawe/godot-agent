"""Read the dsh-style message chrome and turn folding off a real two-turn chat.

Checks what dsh puts on every message (token pill + clock), what it puts under
each tool call (its own result line), and what it does to settled turns (fold
them into one summary row that opens in place).
"""

import os
import shutil
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "benchmarks"))
from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402

TURN_ONE = "必须调用 workspace.read 读取 project.godot 一次，然后用一句话总结。"
TURN_TWO = "只回答数字：1+1 等于几？"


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

    with V2Engine(exe=DEFAULT_EXE, project=project, token="g320chrome", headless=False, timeout=320.0) as engine:
        def tool(name, arguments, confirm=True):
            reply = engine.call("tools/call", {"name": name, "arguments": arguments, "confirm": confirm})
            payload = reply["result"]["structuredContent"]
            return payload.get("data", {}) if payload.get("ok") else {"error": payload.get("code")}

        def nodes(query, limit=16, visible=False):
            found = tool("editor.ui_query", {"query": query, "limit": 1000, "visible_only": visible}).get("nodes") or []
            return [n for n in found if str(n.get("name", "")).startswith(query)][:limit]

        def texts(query, limit=16, visible=False):
            return [str(n.get("text", "")) for n in nodes(query, limit, visible)]

        def send(prompt):
            tool("editor.ui_edit", {"action": "focus", "target": "ChatInput"})
            typed = tool("editor.ui_edit", {"action": "set_text", "target": "ChatInput", "value": prompt})
            assert str(typed.get("text", "")) == prompt, "prompt did not take"
            tool("editor.ui_act", {"action": "key", "value": "Enter", "target": "ChatInput"})

        def wait_done(label):
            deadline = time.time() + 200.0
            while time.time() < deadline:
                time.sleep(2.0)
                status = " | ".join(texts("ChatStatus", 4))
                if "完成" in status or "Done" in status:
                    print(f"    {label} done: {status[:70]}")
                    return True
                if "Failed" in status or "失败" in status:
                    print(f"    {label} failed: {status[:90]}")
                    return False
            print(f"    {label} timed out")
            return False

        print("[0] fresh session")
        for node in nodes("ChatNewButton", 4, True):
            path = str(node.get("path", ""))
            if path:
                tool("editor.ui_act", {"action": "press", "target": path})
                break
        time.sleep(1.5)

        print("[1] first turn: a tool call")
        send(TURN_ONE)
        wait_done("turn 1")

        print("[2] second turn: a plain answer")
        send(TURN_TWO)
        wait_done("turn 2")

        print("[3] message chrome: token pill and clock")
        usage = texts("CardUsage", 20)
        clocks = texts("CardClock", 20)
        for pill in usage[:6]:
            print("    usage:", pill)
        for stamp in clocks[:6]:
            print("    clock:", stamp)
        check("token pill on replies", len(usage) >= 1, True)
        check("clock on messages", len(clocks) >= 2, True)

        print("[4] settled turn folds into one row")
        turns = texts("TurnToggle", 8)
        for line in turns:
            print("    turn:", line)
        check("turn 1 folded", any("Turn 1" in t for t in turns), True)
        check("live turn stays open", any("Turn 2" in t for t in turns), False)

        print("[5] open the folded turn, then read the tool result line")
        for node in nodes("TurnToggle", 8):
            if "Turn 1" in str(node.get("text", "")):
                path = str(node.get("path", ""))
                if path:
                    tool("editor.ui_act", {"action": "press", "target": path})
                break
        time.sleep(2.0)
        after = texts("TurnToggle", 8)
        print("    after open:", after[:4])
        check("turn 1 opened", any("▾" in t and "Turn 1" in t for t in after), True)

        # The result line lives inside the expanded group; folding resets the
        # group, so open every group before reading it.
        for node in nodes("ToolGroupToggle", 16):
            if "Collapse" in str(node.get("text", "")):
                continue
            path = str(node.get("path", ""))
            if path:
                tool("editor.ui_act", {"action": "press", "target": path})
        time.sleep(2.0)
        results = texts("ToolGroupResult", 20)
        details = texts("ToolGroupDetail", 20)
        rows = texts("ToolGroupRow", 20)
        for line in results[:6]:
            print("    result:", line)
        print("    detail lines:", len(details), "rows:", len(rows))
        for line in rows[:4]:
            print("    row:", line[:120])
        check("tool row carries its result", len(results) >= 1 or len(details) >= 1, True)

        print("[6] /view cycles the transcript detail mode")
        tool("editor.ui_edit", {"action": "focus", "target": "ChatInput"})
        tool("editor.ui_edit", {"action": "set_text", "target": "ChatInput", "value": "/view"})
        tool("editor.ui_act", {"action": "press", "target": "ChatSend"})
        time.sleep(1.2)
        commands = texts("ChatCommandRow", 10)
        print("    popup rows:", [c[:44] for c in commands])
        pressed = tool("editor.ui_act", {"action": "press", "target": "ChatCommandRow0"})
        print("    pressed:", pressed.get("ok"), pressed.get("text", ""))
        time.sleep(1.2)
        status = " | ".join(texts("ChatStatus", 4))
        print("    status:", status[:100])
        check("view mode cycled", "Transcript view" in status, True)
        # Return to standard so the shot below (and the next run) starts folded.
        for _ in range(3):
            tool("editor.ui_edit", {"action": "focus", "target": "ChatInput"})
            tool("editor.ui_edit", {"action": "set_text", "target": "ChatInput", "value": "/view"})
            tool("editor.ui_act", {"action": "press", "target": "ChatSend"})
            time.sleep(0.8)
            tool("editor.ui_act", {"action": "press", "target": "ChatCommandRow0"})
            time.sleep(0.9)
        print("    restored:", " | ".join(texts("ChatStatus", 2))[:70])

        print("[7] screenshot")
        tool("editor.view", {"action": "screenshot", "space": "2d", "save_to": "user://agent/chat-chrome-flush.png"})
        tool("editor.ui_query", {"query": "ChatCards", "limit": 20})
        time.sleep(3.0)
        shot = tool("editor.view", {"action": "screenshot", "space": "window", "save_to": "user://agent/chat-chrome.png"})
        print("    shot:", shot.get("error") or "ok")
        src = _app_file("chat-chrome.png")
        if src.exists():
            dst = shot_dir / "chat-chrome.png"
            shutil.copy2(src, dst)
            print("    copied:", dst.stat().st_size, "bytes")
        else:
            print("    missing screenshot")
            ok = False

    print("RESULT:", "PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
