"""Check the dsh-style fold rules on a real two-turn chat.

A folded turn must keep its replies visible (dsh folds the process, not the
answer), carry the ask in its header, and summarize the run with a category
phrase instead of wire tool names.
"""

import os
import shutil
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "benchmarks"))
from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402

TURN_ONE = "必须连续调用 editor.ui_query 两次：先查询 ChatInput，再查询 ChatSend，然后用一句话总结这两次查询。"
TURN_TWO = "只回答数字：2+2 等于几？"
CATEGORY_PHRASES = ("Inspected editor", "Read files", "Edited files", "Operated editor", "Called tools")


def _app_file(name: str) -> Path:
    base = Path(os.environ["APPDATA"]) / "Godot" / "app_userdata"
    direct = base / "G314 Ecology" / "agent" / name
    if direct.exists():
        return direct
    matches = sorted(base.glob(f"*/agent/{name}"), key=lambda item: item.stat().st_mtime)
    return matches[-1] if matches else direct


def main() -> int:
    from harness import live_endpoint_problem

    # This probe types into the real composer and waits for "Done", so it needs
    # the user's configured model endpoint; without one the turn never starts and
    # the run only burns its timeout (docs/324).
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

    with V2Engine(exe=DEFAULT_EXE, project=project, token="g323fold", headless=False, timeout=320.0) as engine:
        def tool(name, arguments, confirm=True):
            reply = engine.call("tools/call", {"name": name, "arguments": arguments, "confirm": confirm})
            payload = reply["result"]["structuredContent"]
            return payload.get("data", {}) if payload.get("ok") else {"error": payload.get("code")}

        def nodes(query, limit=16, visible=False):
            raw = tool("editor.ui_query", {"query": query, "limit": 1000, "visible_only": visible}).get("nodes") or []
            matched = [n for n in raw if str(n.get("name", "")).startswith(query)]
            return (matched or raw)[:limit]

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
                if "Done" in status:
                    print(f"    {label} done: {status[:70]}")
                    return True
                if "Failed" in status:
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

        print("[1] two tool calls, then a stage reply")
        send(TURN_ONE)
        wait_done("turn 1")
        print("[2] second turn settles the first")
        send(TURN_TWO)
        wait_done("turn 2")

        print("[3] folded turn keeps the ask and the reply")
        turns = texts("TurnToggle", 8)
        for line in turns:
            print("    turn:", line)
        check("turn 1 folded", any("Turn 1" in t for t in turns), True)
        check("header carries the ask", any("“" in t for t in turns), True)
        usage = texts("CardUsage", 20)
        print("    usage pills:", usage[:6])
        check("stage reply visible while folded", len(usage) >= 2, True)

        print("[4] open the turn and read the category header")
        for node in nodes("TurnToggle", 8):
            if "Turn 1" in str(node.get("text", "")):
                path = str(node.get("path", ""))
                if path:
                    tool("editor.ui_act", {"action": "press", "target": path})
                break
        time.sleep(2.0)
        for node in nodes("ToolGroupToggle", 8):
            if "Collapse" in str(node.get("text", "")):
                continue
            path = str(node.get("path", ""))
            if path:
                tool("editor.ui_act", {"action": "press", "target": path})
        time.sleep(2.0)
        titles = texts("ToolGroupTitle", 8)
        for line in titles:
            print("    group:", line[:100])
        check("group title is a category phrase", any(any(p in t for p in CATEGORY_PHRASES) for t in titles), True)
        check("group title hides wire names", any("editor.ui_query" in t for t in titles), False)

        print("[5] screenshots: fold open, then the default collapsed view")
        tool("editor.view", {"action": "screenshot", "space": "2d", "save_to": "user://agent/chat-fold-flush.png"})
        time.sleep(2.0)
        shot = tool("editor.view", {"action": "screenshot", "space": "window", "save_to": "user://agent/chat-fold-open.png"})
        print("    open shot:", shot.get("error") or "ok")
        for node in nodes("TurnToggle", 8):
            if "Turn 1" in str(node.get("text", "")):
                path = str(node.get("path", ""))
                if path:
                    tool("editor.ui_act", {"action": "press", "target": path})
                break
        time.sleep(2.0)
        shot = tool("editor.view", {"action": "screenshot", "space": "window", "save_to": "user://agent/chat-fold.png"})
        print("    folded shot:", shot.get("error") or "ok")
        for name in ("chat-fold-open.png", "chat-fold.png"):
            src = _app_file(name)
            if src.exists():
                dst = shot_dir / name
                shutil.copy2(src, dst)
                print("    copied:", dst.name, dst.stat().st_size, "bytes")
            else:
                print("    missing screenshot:", name)
                ok = False

    print("RESULT:", "PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
