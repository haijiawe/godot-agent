"""G321: a failing endpoint must surface the countdown retry row, then the error card."""

import os
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "benchmarks"))
from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402

PROJECT = Path(os.environ["TEMP"]) / "g314_ecology" / "project"
FAILURES = []


def check(label, actual, expected):
    ok = actual == expected
    print(f"  {'OK  ' if ok else 'FAIL'} {label}: {actual} (expected {expected})")
    if not ok:
        FAILURES.append(label)


def main():
    from harness import live_endpoint_problem

    problem = live_endpoint_problem()
    if problem:
        print(f"PROBE_SKIP={problem}")
        return 0

    print("G321 retry chrome")
    os.environ["G321_DEAD_ENDPOINT"] = "1"
    with V2Engine(exe=DEFAULT_EXE, project=PROJECT, token="g321retry", headless=False, timeout=240.0) as engine:

        def tool(name, args):
            reply = engine.call("tools/call", {"name": name, "arguments": args, "confirm": True})
            result = reply.get("result", {})
            if result.get("isError"):
                raise RuntimeError(f"{name} failed: {result}")
            payload = result.get("structuredContent", {})
            return payload.get("data", {}) if payload.get("ok") else {"error": payload.get("code")}

        def texts(name, limit=10):
            payload = tool("editor.ui_query", {"query": name, "limit": 1000, "visible_only": False})
            found = [n for n in (payload.get("nodes") or []) if str(n.get("name", "")).startswith(name)]
            return [str(node.get("text", "")) for node in found[:limit] if node.get("text")]

        print("[0] fresh session")
        tool("editor.ui_act", {"action": "press", "target": "ChatNewButton"})
        time.sleep(1.0)

        print("[1] send into the dead endpoint")
        tool("editor.ui_edit", {"action": "focus", "target": "ChatInput"})
        typed = tool("editor.ui_edit", {"action": "set_text", "target": "ChatInput", "value": "ping"})
        print("    typed:", str(typed.get("text", ""))[:40])
        tool("editor.ui_act", {"action": "key", "value": "Enter", "target": "ChatInput"})
        retry_seen = False
        retry_lines = []
        errors = []
        for _ in range(80):
            time.sleep(0.5)
            if not retry_seen:
                rows = texts("RetryRow", 6)
                lines = texts("RetryText", 6)
                if rows or lines:
                    retry_seen = True
                    retry_lines = lines or rows
                    for line in retry_lines[:4]:
                        print("    retry:", line[:110])
            errors = texts("ErrorTitle", 6)
            if errors and retry_seen:
                break
        for line in errors[:4]:
            print("    error:", line[:110])
        check("retry row shown", retry_seen, True)
        check("error card after retries", len(errors) >= 1, True)

    print("RESULT:", "PASS" if not FAILURES else "FAIL")
    if FAILURES and engine is not None:
        try:
            print("--- engine log tail ---")
            print(Path(engine.log_path).read_text(encoding="utf-8", errors="replace")[-3000:])
        except Exception as exc:  # noqa: BLE001
            print("log unreadable:", exc)
    sys.exit(0 if not FAILURES else 1)


if __name__ == "__main__":
    main()
