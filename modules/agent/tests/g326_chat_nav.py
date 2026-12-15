import os
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "benchmarks"))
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

    project = Path(os.environ["TEMP"]) / "g314_ecology" / "project"
    shot_dir = Path(r"D:\godot-master\dsh2-shots")
    ok = True

    def check(label, value, expected):
        nonlocal ok
        good = value == expected
        ok = ok and good
        print(f"  {'OK  ' if good else 'FAIL'} {label}: {value!r} (expected {expected!r})")

    with V2Engine(exe=DEFAULT_EXE, project=project, token="g326nav", headless=False, timeout=240.0) as engine:
        def tool(name, arguments, confirm=True):
            reply = engine.call("tools/call", {"name": name, "arguments": arguments, "confirm": confirm})
            payload = reply["result"]["structuredContent"]
            return payload.get("data", {}) if payload.get("ok") else {"error": payload.get("code")}

        def nodes(query, limit=16, visible=True):
            return tool("editor.ui_query", {"query": query, "limit": limit, "visible_only": visible}).get("nodes") or []

        def texts(query, limit=16):
            return [str(n.get("text", "")) for n in nodes(query, limit) if str(n.get("text", ""))]

        def send(prompt):
            typed = tool("editor.ui_edit", {"action": "set_text", "target": "ChatInput", "value": prompt})
            assert str(typed.get("text", "")) == prompt, "prompt did not take"
            time.sleep(0.4)
            tool("editor.ui_act", {"action": "press", "target": "ChatSend"})

        def wait_done(label):
            deadline = time.time() + 120.0
            while time.time() < deadline:
                time.sleep(2.0)
                status = " | ".join(texts("ChatStatus", 4))
                if "Done" in status or "Failed" in status:
                    print(f"    {label}:", status[:80])
                    return status
            print(f"    {label}: timeout")
            return ""

        tool("editor.ui_act", {"action": "press", "target": "ChatNewButton"})
        time.sleep(2.5)

        print("[1] three turns build the rail")
        for n in (1, 2, 3):
            send(f"只回答数字：{n}")
            wait_done(f"turn {n}")
        ticks = nodes("TurnTick", 8)
        print("    ticks:", [n.get("name") for n in ticks])
        check("rail is visible with three turns", len(ticks) >= 3, True)

        print("[2] a tick jumps back to its turn")
        before = nodes("TurnAnchor1", 4)
        check("turn 1 has an anchor", len(before) >= 1, True)
        scroll_rect = nodes("ChatBodyScroll", 2)[0]["rect"]
        print("    viewport:", scroll_rect)
        tick1 = [n for n in ticks if str(n.get("name")) == "TurnTick1"]
        if tick1:
            tool("editor.ui_act", {"action": "press", "target": str(tick1[0].get("path", ""))})
            time.sleep(1.2)
        after = nodes("TurnAnchor1", 4)
        if after:
            y = float(after[0]["rect"][1])
            print("    anchor y after jump:", round(y, 1))
            check("turn 1 moved into the viewport", y >= float(scroll_rect[1]) - 10 and y <= float(scroll_rect[1]) + 80, True)

        tool("editor.view", {"action": "screenshot", "space": "window", "save_to": "user://agent/chat-turnrail.png"})
        time.sleep(1.2)
        shot = _app_file("chat-turnrail.png")
        if shot.exists():
            (shot_dir / "chat-turnrail.png").write_bytes(shot.read_bytes())
            print(f"    copied: chat-turnrail.png {shot.stat().st_size} bytes")

        print("[3] a failed run gets an inline retry")
        send("调用 workspace.read 读取 res://__missing_g326.gd 一次，不要重试，只回一句结果。")
        wait_done("failing turn")
        retries = nodes("ToolGroupRetry", 4)
        check("failed group exposes Retry", len(retries) >= 1, True)
        titles = texts("ToolGroupTitle", 8)
        print("    group titles:", [t[:70] for t in titles])
        # The failure may arrive as a tool card with a failed status; the header
        # must carry the red mark, not the success check.
        check("failed group is marked", any(t.startswith("✕") for t in titles), True)

        tool("editor.view", {"action": "screenshot", "space": "window", "save_to": "user://agent/chat-tool-failed.png"})
        time.sleep(1.2)
        shot2 = _app_file("chat-tool-failed.png")
        if shot2.exists():
            (shot_dir / "chat-tool-failed.png").write_bytes(shot2.read_bytes())
            print(f"    copied: chat-tool-failed.png {shot2.stat().st_size} bytes")

    print("RESULT:", "PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
