"""Check the polished chat surface: clamped group body, live clock, context row,
and the clickable group anchor."""

import os
import re
import shutil
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "benchmarks"))
from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402

TURN_ONE = (
    "这是一次界面压力测试，请原样执行：依次调用下列工具各一次，不要重复、不要跳过："
    "scene.list、workspace.list、resource.list、project.get、logs.read、resource.query、font.query。"
    "调用期间不要输出任何中间说明或分步汇报，全部调用结束后再用一句话总结。"
    "能成功就成功，不能成功也照常调用并记录错误。"
)
TURN_TWO = "只回答数字：5+5 等于几？"
TURN_THREE = "调用 workspace.read 读取 res://polish_target.gd 一次，然后用一句话总结。"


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
    (project / "polish_target.gd").write_text(
        "extends Node\n\n# g324 anchor target\nfunc _ready() -> void:\n\tprint(\"polish\")\n",
        encoding="utf-8",
    )
    os.environ["G324_FORCE_COMPACT"] = "1"
    ok = True

    def check(label, value, expected):
        nonlocal ok
        good = value == expected
        ok = ok and good
        print(f"  {'OK  ' if good else 'FAIL'} {label}: {value!r} (expected {expected!r})")

    with V2Engine(exe=DEFAULT_EXE, project=project, token="g324polish", headless=False, timeout=320.0) as engine:
        def tool(name, arguments, confirm=True):
            reply = engine.call("tools/call", {"name": name, "arguments": arguments, "confirm": confirm})
            payload = reply["result"]["structuredContent"]
            return payload.get("data", {}) if payload.get("ok") else {"error": payload.get("code")}

        def nodes(query, limit=16, visible=False):
            return tool("editor.ui_query", {"query": query, "limit": limit, "visible_only": visible}).get("nodes") or []

        def texts(query, limit=16, visible=False):
            return [str(n.get("text", "")) for n in nodes(query, limit, visible)]

        def send(prompt):
            tool("editor.ui_edit", {"action": "focus", "target": "ChatInput"})
            typed = tool("editor.ui_edit", {"action": "set_text", "target": "ChatInput", "value": prompt})
            assert str(typed.get("text", "")) == prompt, "prompt did not take"
            tool("editor.ui_act", {"action": "key", "value": "Enter", "target": "ChatInput"})

        def wait_done(label):
            deadline = time.time() + 220.0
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

        def copy_shot(name):
            src = _app_file(name)
            if not src.exists():
                print("    missing screenshot:", name)
                return False
            dst = shot_dir / name
            shutil.copy2(src, dst)
            print("    copied:", dst.name, dst.stat().st_size, "bytes")
            return True

        print("[0] fresh session")
        for node in nodes("ChatNewButton", 4, True):
            path = str(node.get("path", ""))
            if path:
                tool("editor.ui_act", {"action": "press", "target": path})
                break
        time.sleep(1.5)

        print("[1] long tool run + live clock")
        send(TURN_ONE)
        samples = []
        deadline = time.time() + 220.0
        while time.time() < deadline:
            time.sleep(2.0)
            status = " | ".join(texts("ChatStatus", 4))
            if status:
                samples.append(status)
            if "Done" in status or "Failed" in status:
                print("    end:", status[:80])
                break
        live = [s for s in samples if re.search(r" · \d+s", s)]
        print("    sampled:", [s[:58] for s in samples[:4]])
        check("status carries a live clock", len(live) >= 1, True)

        print("[2] settle the first turn")
        send(TURN_TWO)
        wait_done("turn 2")

        print("[3] compaction row is visible")
        rows = texts("ContextRowText", 8)
        print("    context rows:", rows)
        check("context row rendered", len(rows) >= 1, True)
        check("context row reads cleanly", "compacted" in (rows[0] if rows else "") and "Â" not in (rows[0] if rows else ""), True)

        print("[4] open the long group")
        for node in nodes("TurnToggle", 8):
            if "Turn 1" in str(node.get("text", "")) and "▸" in str(node.get("text", "")):
                tool("editor.ui_act", {"action": "press", "target": str(node.get("path", ""))})
                break
        time.sleep(2.0)
        for node in nodes("ToolGroupToggle", 8):
            if "Details" in str(node.get("text", "")):
                tool("editor.ui_act", {"action": "press", "target": str(node.get("path", ""))})
        time.sleep(2.0)
        print("    group:", texts("ToolGroupTitle", 8)[:3])
        scrolls = nodes("ToolGroupScroll", 8)
        viewports = nodes("ToolGroupViewport", 8)
        fades = nodes("ToolGroupFadeBottom", 8)
        check("group body has a scroll viewport", len(scrolls) >= 1 and len(viewports) >= 1, True)
        check("fade exists for long runs", len(fades) >= 1, True)
        # Following the tail hides the top of a long group; scroll the transcript
        # up so the shot shows the header, the clamped body and its bottom fade.
        for _ in range(5):
            tool("editor.ui_act", {"action": "scroll", "target": "ChatBodyScroll", "value": "up"})
            time.sleep(0.4)
        time.sleep(1.5)
        tool("editor.view", {"action": "screenshot", "space": "2d", "save_to": "user://agent/chat-polish-flush.png"})
        time.sleep(2.0)
        tool("editor.view", {"action": "screenshot", "space": "window", "save_to": "user://agent/chat-polish.png"})
        ok = copy_shot("chat-polish.png") and ok

        print("[5] anchor opens the file")
        send(TURN_THREE)
        wait_done("turn 3")
        for node in nodes("ToolGroupToggle", 8):
            if "Details" in str(node.get("text", "")):
                tool("editor.ui_act", {"action": "press", "target": str(node.get("path", ""))})
        time.sleep(2.0)
        anchors = nodes("ToolGroupAnchor", 8)
        check("group header exposes an anchor", len(anchors) >= 1, True)
        if anchors:
            tool("editor.ui_act", {"action": "press", "target": str(anchors[0].get("path", ""))})
            time.sleep(0.8)
            status = " | ".join(texts("ChatStatus", 4))
            print("    after anchor:", status[:80])
            check("anchor opened a file", "Opened" in status or "opened" in status, True)
        time.sleep(0.5)
        tool("editor.view", {"action": "screenshot", "space": "window", "save_to": "user://agent/chat-polish-anchor.png"})
        ok = copy_shot("chat-polish-anchor.png") and ok

    print("RESULT:", "PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
