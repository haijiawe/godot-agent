"""Ask for a turn that moves the editor, then read the receipts it left.

The execution stage used to carry "what did this step touch in the editor".
It is gone now, so the tool rows have to carry the same receipt themselves:
one muted `Editor: screen Script · select UiRoot` line under the arguments.
This probe drives a real turn that switches screens and selects nodes, then
reads those labels and grabs the panel.
"""

import os
import shutil
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "benchmarks"))
from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402

PROMPT = (
    "必须调用工具完成，不要只查询：先用 editor.view 把主屏切到 script，"
    "再用 editor.view 切回 2d。做完用一句话总结。"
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

    with V2Engine(exe=DEFAULT_EXE, project=project, token="g318receipt", headless=False, timeout=260.0) as engine:
        def tool(name, arguments, confirm=True, dry_run=False):
            reply = engine.call("tools/call", {"name": name, "arguments": arguments, "confirm": confirm, "dry_run": dry_run})
            payload = reply["result"]["structuredContent"]
            return payload.get("data", {}) if payload.get("ok") else {"error": payload.get("code"), "message": payload.get("message")}

        print("[1] type a prompt that has to move the editor")
        tool("editor.ui_edit", {"action": "focus", "target": "ChatInput"})
        typed = tool("editor.ui_edit", {"action": "set_text", "target": "ChatInput", "value": PROMPT})
        check("prompt typed", str(typed.get("text", "")) == PROMPT, True)

        print("[2] send")
        tool("editor.ui_act", {"action": "key", "value": "Enter", "target": "ChatInput"})

        print("[3] the new turn must show up in the transcript")
        before = len(tool("editor.ui_query", {"query": "CardEditMessage", "limit": 60, "visible_only": False}).get("nodes") or [])
        deadline = time.time() + 200.0
        edits = before
        groups = []
        while time.time() < deadline:
            time.sleep(8.0)
            edits = len(tool("editor.ui_query", {"query": "CardEditMessage", "limit": 60, "visible_only": False}).get("nodes") or [])
            groups = tool("editor.ui_query", {"query": "ToolGroupTitle", "limit": 40, "visible_only": False}).get("nodes") or []
            st = tool("editor.ui_query", {"query": "ChatStatus", "limit": 6, "visible_only": False}).get("nodes") or []
            done = any("完成" in str(x.get("text", "")) or "Done" in str(x.get("text", "")) for x in st)
            if edits > before and done:
                break
        print("    user bubbles:", before, "->", edits)
        check("new user turn rendered", edits > before, True)
        for node in groups[:6]:
            print("    group:", str(node.get("text", ""))[:100])

        print("[4] expand every tool group so rows show their arguments too")
        toggles = tool("editor.ui_query", {"query": "ToolGroupToggle", "limit": 20}).get("nodes") or []
        for node in toggles:
            text = str(node.get("text", ""))
            if "Collapse" in text:
                continue
            path = str(node.get("path", ""))
            if path:
                tool("editor.ui_act", {"action": "press", "target": path})
        time.sleep(2.0)
        rows = tool("editor.ui_query", {"query": "ToolGroupRow", "limit": 20}).get("nodes") or []
        print("    rows:", len(rows))
        for node in rows[:8]:
            print("     ", str(node.get("text", ""))[:120])

        print("[5] screenshot")
        tool("editor.view", {"action": "screenshot", "space": "2d", "save_to": "user://agent/chat-receipts-flush.png"})
        tool("editor.ui_query", {"query": "ChatCards", "limit": 20})
        time.sleep(3.0)
        shot = tool("editor.view", {"action": "screenshot", "space": "window", "save_to": "user://agent/chat-receipts.png"})
        print("    shot:", shot.get("error") or "ok")
        src = _app_file("chat-receipts.png")
        if src.exists():
            dst = shot_dir / "chat-receipts.png"
            shutil.copy2(src, dst)
            print("    copied:", dst.stat().st_size, "bytes")
        else:
            print("    missing screenshot")
            ok = False

    print("RESULT:", "PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
