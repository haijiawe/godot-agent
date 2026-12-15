"""Verify the dsh-style deliberation row in a real turn.

dsh keeps the model's reasoning as its own disclosure above the answer. This
probe asks a question that forces reasoning, watches the panel while the turn is
in flight (the preview has to move, not just appear at the end), then opens the
row and reads the full deliberation.

Requires a model that actually streams `reasoning_content` — the gateway's
`auto/hy4flash-free` does; `auto/deepseek-v4.1-flash` reports 0 reasoning tokens.
"""

import os
import shutil
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "benchmarks"))
from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402

PROMPT = "Answer in under 90 words: why does 0.1 + 0.2 not equal 0.3 in binary floating point? Give one concrete example."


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

    with V2Engine(exe=DEFAULT_EXE, project=project, token="g319think", headless=False, timeout=300.0) as engine:
        def tool(name, arguments, confirm=True):
            reply = engine.call("tools/call", {"name": name, "arguments": arguments, "confirm": confirm})
            payload = reply["result"]["structuredContent"]
            return payload.get("data", {}) if payload.get("ok") else {"error": payload.get("code")}

        def nodes(query, limit=12, visible=False):
            return tool("editor.ui_query", {"query": query, "limit": limit, "visible_only": visible}).get("nodes") or []

        def texts(query, limit=12, visible=False):
            return [str(n.get("text", "")) for n in nodes(query, limit, visible)]

        def think_nodes(prefix, limit=1000, visible=False):
            return [n for n in nodes(prefix, limit, visible) if str(n.get("name", "")).startswith(prefix)]

        def think_texts(prefix, limit=1000, visible=False):
            return [str(n.get("text", "")) for n in think_nodes(prefix, limit, visible)]

        print("[0] start from a clean session so the screenshot shows one turn")
        for node in nodes("ChatNewButton", 4, True):
            path = str(node.get("path", ""))
            if path:
                tool("editor.ui_act", {"action": "press", "target": path})
                break
        time.sleep(1.5)

        print("[1] type the question and send it")
        tool("editor.ui_edit", {"action": "focus", "target": "ChatInput"})
        typed = tool("editor.ui_edit", {"action": "set_text", "target": "ChatInput", "value": PROMPT})
        check("prompt typed", str(typed.get("text", "")) == PROMPT, True)
        tool("editor.ui_act", {"action": "key", "value": "Enter", "target": "ChatInput"})

        print("[2] watch the row while the turn runs")
        preview_samples = []
        saw_streaming = False
        started = time.time()
        deadline = time.time() + 230.0
        while time.time() < deadline:
            time.sleep(1.0)
            status = " | ".join(texts("ChatStatus", 4))
            toggles = think_texts("ThinkToggle", 8)
            previews = think_texts("ThinkPreview", 8)
            live_now = any("thinking" in t.lower() or "思考中" in t for t in toggles)
            if live_now and previews:
                preview_samples.append(previews[-1])
            if live_now:
                saw_streaming = True
            print(f"    t+{int(time.time() - started):02d}s status={status[:40]!r} toggles={toggles[:3]} previews={[len(p) for p in previews]}")
            if "完成" in status or "Done" in status or "Failed" in status:
                break
        print("    preview samples:", len(preview_samples))
        for sample in preview_samples[:5]:
            print("     ", sample[:80])
        distinct = len({s for s in preview_samples if s})
        settled_previews = think_texts("ThinkPreview", 8)
        fallback = bool(preview_samples) and bool(settled_previews) and preview_samples[0] != settled_previews[-1]
        check("preview moved while streaming", distinct >= 2 or fallback, True)
        check("live state shown", saw_streaming, True)

        print("[3] the settled turn keeps the Think row")
        toggles = think_texts("ThinkToggle", 12)
        print("    toggles:", toggles[:4])
        check("think row rendered", len(toggles) > 0, True)

        print("[4] open it and read the deliberation")
        toggle_nodes = think_nodes("ThinkToggle", 12)
        path = str(toggle_nodes[0].get("path", "")) if toggle_nodes else ""
        print("    open toggle path:", path)
        if path:
            press_reply = tool("editor.ui_act", {"action": "press", "target": path})
            print("    press reply:", str(press_reply)[:120])
        time.sleep(2.0)
        opened_bodies = think_nodes("ThinkBody", 8)
        print("    body visible after open:", [(n.get("name"), n.get("visible")) for n in opened_bodies])
        bodies = think_texts("ThinkBody", 8)
        print("    think body chars:", [len(b) for b in bodies])
        check("deliberation readable", any(n.get("visible") and len(str(n.get("text", ""))) > 40 for n in opened_bodies), True)

        print("[4b] screenshot with the row open")
        tool("editor.view", {"action": "screenshot", "space": "2d", "save_to": "user://agent/chat-think-open-flush.png"})
        tool("editor.ui_query", {"query": "ChatCards", "limit": 20})
        time.sleep(3.0)
        shot = tool("editor.view", {"action": "screenshot", "space": "window", "save_to": "user://agent/chat-think-open.png"})
        print("    open shot:", shot.get("error") or "ok")
        src_open = _app_file("chat-think-open.png")
        if src_open.exists():
            shutil.copy2(src_open, shot_dir / "chat-think-open.png")

        print("[4c] fold it back: the default state has to be one quiet line")
        fresh_toggles = think_nodes("ThinkToggle", 12)
        fresh_path = str(fresh_toggles[0].get("path", "")) if fresh_toggles else path
        print("    fold toggle paths:", [n.get("path") for n in fresh_toggles[:2]])
        tool("editor.ui_act", {"action": "press", "target": fresh_path or path})
        time.sleep(2.0)
        body_nodes_after = think_nodes("ThinkBody", 8)
        bodies_after = [n for n in body_nodes_after if n.get("visible")]
        print("    body nodes after fold:", [(n.get("name"), n.get("visible")) for n in body_nodes_after])
        check("deliberation folded away", len(bodies_after) == 0, True)

        print("[5] screenshot the folded transcript")
        tool("editor.view", {"action": "screenshot", "space": "2d", "save_to": "user://agent/chat-think-flush.png"})
        tool("editor.ui_query", {"query": "ChatCards", "limit": 20})
        time.sleep(3.0)
        shot = tool("editor.view", {"action": "screenshot", "space": "window", "save_to": "user://agent/chat-think.png"})
        print("    shot:", shot.get("error") or "ok")
        src = _app_file("chat-think.png")
        if src.exists():
            dst = shot_dir / "chat-think.png"
            shutil.copy2(src, dst)
            print("    copied:", dst.stat().st_size, "bytes")
        else:
            print("    missing screenshot")
            ok = False

    print("RESULT:", "PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
