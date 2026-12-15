"""Drive a real tool-using turn through the Agent panel's own controls.

The previous probe only checked plain chat. This one sends a request that has
to call tools, then reads the cards and the execution-stage timeline the dock
built for those calls, and screenshots the panel so the polish pass has real
evidence instead of a promise.
"""

import os
import shutil
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "benchmarks"))
from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402

PROMPT = (
    "列出项目里所有场景文件，再查询当前打开场景的节点树，"
    "补充每个节点的类型。全部用工具完成，最后用两句话总结。"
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

    with V2Engine(exe=DEFAULT_EXE, project=project, token="g317tools", headless=False, timeout=260.0) as engine:
        def tool(name, arguments, confirm=True, dry_run=False):
            reply = engine.call("tools/call", {"name": name, "arguments": arguments, "confirm": confirm, "dry_run": dry_run})
            payload = reply["result"]["structuredContent"]
            return payload.get("data", {}) if payload.get("ok") else {"error": payload.get("code"), "message": payload.get("message")}

        print("[1] focus composer and type a tool request")
        tool("editor.ui_edit", {"action": "focus", "target": "ChatInput"})
        typed = tool("editor.ui_edit", {"action": "set_text", "target": "ChatInput", "value": PROMPT})
        check("prompt typed", str(typed.get("text", "")) == PROMPT, True)

        print("[2] press Enter")
        tool("editor.ui_act", {"action": "key", "value": "Enter", "target": "ChatInput"})

        print("[3] wait for tool cards")
        deadline = time.time() + 235.0
        cards = []
        while time.time() < deadline:
            time.sleep(5.0)
            found = tool("editor.ui_query", {"query": "CardToggle", "limit": 40})
            cards = found.get("nodes") or []
            if cards:
                break
        print("    CardToggle count:", len(cards))
        for card in cards[:6]:
            print("     ", card.get("name"), "|", str(card.get("text", ""))[:70])

        print("[4] read the editor receipts the tool rows carry")
        time.sleep(3.0)
        stage = tool("editor.ui_query", {"query": "ToolGroupEditor", "limit": 10})
        for node in (stage.get("nodes") or []):
            print("    editor:", str(node.get("text", ""))[:220])

        print("[4b] expand the last tool group so the details are visible")
        toggle_state = tool("editor.ui_query", {"query": "ToolGroupToggle", "limit": 10})
        nodes = toggle_state.get("nodes") or []
        paths = [str(n.get("path", "")) for n in nodes if "详情" in str(n.get("text", "")) or "Expand" in str(n.get("text", "")) or "Details" in str(n.get("text", ""))]
        print("    expandable paths:", len(paths))
        if paths:
            toggle = tool("editor.ui_act", {"action": "press", "target": paths[-1]})
            print("    expand:", toggle.get("error") or "ok")
            time.sleep(2.0)
        rows = tool("editor.ui_query", {"query": "ToolGroupDetail", "limit": 10})
        for node in (rows.get("nodes") or []):
            print("    detail:", str(node.get("text", ""))[:180].replace("\n", " / "))
        receipts = tool("editor.ui_query", {"query": "ToolGroupEditor", "limit": 10})
        for node in (receipts.get("nodes") or []):
            print("    editor:", str(node.get("text", ""))[:220])

        print("[5] screenshot")
        # A window grab right after a heavy turn can catch an unrendered frame;
        # one 2D grab first forces the renderer to flush, then the window shot
        # carries the panel as the user sees it.
        tool("editor.view", {"action": "screenshot", "space": "2d", "save_to": "user://agent/chat-tools-flush.png"})
        tool("editor.ui_query", {"query": "ChatCards", "limit": 20})
        time.sleep(3.0)
        shot = tool("editor.view", {"action": "screenshot", "space": "window", "save_to": "user://agent/chat-tools.png"})
        print("    shot:", shot.get("error") or "ok")
        src = _app_file("chat-tools.png")
        if src.exists():
            dst = shot_dir / "chat-tools.png"
            shutil.copy2(src, dst)
            print("    copied:", dst.stat().st_size, "bytes")
        else:
            print("    missing screenshot")
            ok = False

    print("RESULT:", "PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
