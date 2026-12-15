"""G322: the send path on its own, then the retry chrome against a dead endpoint.

Run twice:
  G322_MODE=normal  -> a plain prompt must get an answer (proves the send path)
  G322_MODE=dead    -> with G321_DEAD_ENDPOINT the status line must count down a retry
"""

import os
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "benchmarks"))
from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402

PROJECT = Path(os.environ["TEMP"]) / "g314_ecology" / "project"
MODE = os.environ.get("G322_MODE", "normal")
FAILURES = []


def check(label, actual, expected):
    ok = actual == expected
    print(f"  {'OK  ' if ok else 'FAIL'} {label}: {actual} (expected {expected})")
    if not ok:
        FAILURES.append(label)


def _app_file(name: str) -> Path:
    base = Path(os.environ["APPDATA"]) / "Godot" / "app_userdata"
    direct = base / "G314 Ecology" / "agent" / name
    if direct.exists():
        return direct
    matches = sorted(base.glob(f"*/agent/{name}"), key=lambda item: item.stat().st_mtime)
    return matches[-1] if matches else direct


def main():
    from harness import live_endpoint_problem

    problem = live_endpoint_problem()
    if problem:
        print(f"PROBE_SKIP={problem}")
        return 0

    print(f"G322 send/retry [{MODE}]")
    if MODE == "dead":
        os.environ["G321_DEAD_ENDPOINT"] = "1"
    engine = None
    with V2Engine(exe=DEFAULT_EXE, project=PROJECT, token=f"g322{MODE}", headless=False, timeout=240.0) as engine:

        def tool(name, arguments):
            reply = engine.call("tools/call", {"name": name, "arguments": arguments, "confirm": True})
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

        print("[0] fresh session")
        tool("editor.ui_act", {"action": "press", "target": "ChatNewButton"})
        time.sleep(1.2)

        print("[1] send ping")
        send("ping")
        time.sleep(0.8)
        first = " | ".join(texts("ChatStatus", 4))
        print("    status after send:", first[:110])

        if MODE == "normal":
            deadline = time.time() + 90.0
            done = False
            while time.time() < deadline:
                time.sleep(2.0)
                status = " | ".join(texts("ChatStatus", 4))
                if "完成" in status or "Done" in status:
                    print("    status:", status[:110])
                    done = True
                    break
                if "Failed" in status or "失败" in status:
                    print("    failed status:", status[:110])
                    break
            check("plain reply arrived", done, True)
        else:
            saw_retry = False
            for tick in range(20):
                time.sleep(2.0)
                status = " | ".join(texts("ChatStatus", 4))
                print(f"    [{tick * 2 + 2}s] {status[:120]}")
                if "retrying" in status:
                    saw_retry = True
                    break
                if "Failed" in status or "失败" in status:
                    print("    failed fast; retry window missed")
                    break
            retry_rows = texts("RetryRow", 6)
            for line in retry_rows[:4]:
                print("    retry row:", line)
            check("retry countdown visible", saw_retry or len(retry_rows) >= 1, True)
            deadline = time.time() + 60.0
            while time.time() < deadline:
                time.sleep(2.0)
                status = " | ".join(texts("ChatStatus", 4))
                print("    wait:", status[:110])
                if "Failed" in status or "失败" in status:
                    break
            errors = texts("ErrorTitle", 6)
            for line in errors[:4]:
                print("    error:", line)
            check("error card after retries", len(errors) >= 1, True)
            tool("editor.view", {"action": "screenshot", "space": "2d"})
            time.sleep(1.2)
            tool("editor.view", {"action": "screenshot", "space": "window", "save_to": "user://agent/g322-retry.png"})
            time.sleep(0.6)
            shot_src = _app_file("g322-retry.png")
            if shot_src.exists():
                import shutil
                shutil.copy2(shot_src, r"D:\godot-master\dsh2-shots\g322-retry.png")
                print("    shot copied:", shot_src.stat().st_size, "bytes")
            else:
                print("    shot missing:", shot_src)

    print("RESULT:", "PASS" if not FAILURES else "FAIL")
    if FAILURES and engine is not None:
        try:
            print("--- engine log tail ---")
            print(Path(engine.log_path).read_text(encoding="utf-8", errors="replace")[-2500:])
        except Exception as exc:  # noqa: BLE001
            print("log unreadable:", exc)
    sys.exit(0 if not FAILURES else 1)


if __name__ == "__main__":
    main()
