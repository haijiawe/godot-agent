"""G293: the step budget is also a reply budget.

A real run (G291) burned all 56 steps on probing tools and ended at
`STATUS=max_steps` with no answer for the user. This suite drives a fake
OpenAI-compatible SSE server and checks four things:

1. wind-down text appears in the system prompt once only `wind_down_steps`
   rounds are left, and never earlier;
2. when the budget is exhausted, exactly one extra request is made, with
   `tools` omitted entirely (the provider has nothing to call);
3. that wrap-up answer becomes a normal assistant message and the status is
   `done:summary` instead of `max_steps`;
4. a tool call emitted during the wrap-up is dropped, not executed;
5. `summary_turn: false` restores the old hard stop at exactly `max_steps`.

Run: python tests/g293_step_budget.py
"""

from __future__ import annotations

import argparse
import json
import shutil
import sys
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "benchmarks"))
sys.path.insert(0, str(REPO / "tests"))

from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402

FIXTURE = REPO / "tests" / "fixtures" / "g291-breakout-start"
MAX_STEPS = 3
WIND_DOWN = 2

REQUESTS: list[dict] = []
DECISIONS: list[tuple[str, int]] = []
LOCK = threading.Lock()


def _sse(payload: dict | str) -> str:
    body = payload if isinstance(payload, str) else json.dumps(payload, ensure_ascii=False)
    return f"data: {body}\n\n"


def _tool_call(call_id: str, name: str, args: dict) -> str:
    return (
        _sse({"choices": [{"delta": {"role": "assistant"}}]})
        + _sse(
            {
                "choices": [
                    {
                        "delta": {
                            "tool_calls": [
                                {
                                    "index": 0,
                                    "id": call_id,
                                    "type": "function",
                                    "function": {"name": name, "arguments": json.dumps(args)},
                                }
                            ]
                        }
                    }
                ]
            }
        )
        + _sse({"choices": [{"delta": {}, "finish_reason": "tool_calls"}]})
        + _sse({"choices": [], "usage": {"prompt_tokens": 120, "completion_tokens": 12}})
        + _sse("[DONE]")
    )


def _final(text: str, with_tool_call: tuple[str, str, dict] | None = None) -> str:
    stream = _sse({"choices": [{"delta": {"role": "assistant", "content": text}}]})
    if with_tool_call is not None:
        call_id, name, args = with_tool_call
        stream += _sse(
            {
                "choices": [
                    {
                        "delta": {
                            "tool_calls": [
                                {
                                    "index": 0,
                                    "id": call_id,
                                    "type": "function",
                                    "function": {"name": name, "arguments": json.dumps(args)},
                                }
                            ]
                        }
                    }
                ]
            }
        )
    finish = "tool_calls" if with_tool_call is not None else "stop"
    return (
        stream
        + _sse({"choices": [{"delta": {}, "finish_reason": finish}]})
        + _sse({"choices": [], "usage": {"prompt_tokens": 120, "completion_tokens": 12}})
        + _sse("[DONE]")
    )


def _mode_of(body: dict) -> str:
    for message in reversed(body.get("messages", []) or []):
        if isinstance(message, dict) and message.get("role") == "user":
            text = str(message.get("content", ""))
            for name in ("summary", "drop", "nosummary", "off", "dsml", "dsml_mixed", "diff", "diff_tail",
                         "staged"):
                if f"MODE:{name}]" in text:
                    return name
    return "summary"


DSML_CALL = '<｜DSML｜ calls>\n<｜DSML｜ invoke name="playtest_run">\n\n</｜DSML｜ invoke>\n</｜DSML｜ calls>'


def decide(body: dict) -> str:
    mode = _mode_of(body)
    tools = body.get("tools") or []
    with LOCK:
        DECISIONS.append((mode, len(tools)))
    if tools:
        # Keep the tool call cheap. "staged" deliberately writes through the
        # review overlay so the budget line has to report the pending file.
        if mode == "staged":
            return _tool_call("call_write", "workspace_write",
                              {"path": "res://g293_staged.txt", "content": "hello\n"})
        return _tool_call("call_read", "workspace_read", {"path": "res://project.godot"})
    if mode == "drop":
        return _final(
            "本轮总结：游戏已经能玩，文件在 breakout/main.gd。",
            with_tool_call=("call_extra", "workspace_read", {"path": "res://project.godot"}),
        )
    if mode == "nosummary":
        return _final("")
    if mode == "dsml":
        # Real behaviour of auto/deepseek-v4.1-flash: with no `tools` it still
        # tries to call one in plain-text markup.
        return _final(DSML_CALL)
    if mode == "dsml_mixed":
        return _final("文件已经写完，脚本没有报错。现在准备验证。\n\n" + DSML_CALL)
    if mode == "diff":
        # Same model, second observed shape: it prints the patch it wanted to
        # send as prose instead of summarising.
        return _final(
            "+++ b/breakout/main.gd\n@@ -258,10 +258,15 @@\n-\t\tbreak\n+\t\treturn\n"
        )
    if mode == "diff_tail":
        return _final(
            "砖块和计分已经能跑。\n\n+++ b/breakout/main.gd\n@@ -1,3 +1,3 @@\n-a\n+b\n"
        )
    return _final("本轮总结：已经完成主要功能，文件在 breakout/main.gd，验证方式见 playtest。")


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def do_POST(self) -> None:  # noqa: N802 - BaseHTTPRequestHandler API
        length = int(self.headers.get("Content-Length", "0"))
        raw = self.rfile.read(length) if length else b"{}"
        try:
            body = json.loads(raw.decode("utf-8"))
        except json.JSONDecodeError:
            body = {}
        with LOCK:
            REQUESTS.append(body)
        payload = decide(body).encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Content-Length", str(len(payload)))
        self.end_headers()
        self.wfile.write(payload)

    def log_message(self, _format: str, *_args: object) -> None:
        return


def ui(engine: V2Engine, payload: dict) -> dict:
    reply = engine.call("agent/ui_command", payload)
    if "error" in reply:
        raise RuntimeError(f"ui_command failed: {reply['error']} payload={payload}")
    return reply["result"]


def llm_state(engine: V2Engine) -> dict:
    reply = engine.call("agent/ui_state", {})
    if "error" in reply:
        raise RuntimeError(f"ui_state failed: {reply['error']}")
    return (reply["result"] or {}).get("llm", {}) or {}


def wait_done(engine: V2Engine, timeout: float) -> dict:
    deadline = time.monotonic() + timeout
    last: dict = {}
    while time.monotonic() < deadline:
        last = llm_state(engine)
        if str(last.get("phase", "")) in {"done", "failed"}:
            return last
        pending = last.get("pending_approval", {})
        if pending:
            # Should never happen: the fake model only calls read-only tools.
            print(f"WARN unexpected_approval {pending.get('tool', '?')}", flush=True)
            ui(engine, {"action": "approve", "chat_id": last.get("chat_id", ""), "remember": False})
        time.sleep(0.1)
    last["_timeout"] = True
    return last


def configure(engine: V2Engine, endpoint: str, summary_turn: bool) -> None:
    result = ui(engine, {
        "action": "configure",
        "options": {
            "endpoint": endpoint,
            "model": "fake/g293",
            "api_key": "test",
            "api_style": "openai",
            "max_steps": MAX_STEPS,
            "wind_down_steps": WIND_DOWN,
            "summary_turn": summary_turn,
            "max_tokens": 1024,
            "context_tokens": 8192,
            "plan_auto": False,
            "auto_continue": True,
            "timeout_sec": 30,
        },
    })
    if not bool(result.get("ok", False)):
        raise RuntimeError(f"configure failed: {result}")


def system_text(body: dict) -> str:
    parts = []
    for message in body.get("messages", []) or []:
        if isinstance(message, dict) and message.get("role") == "system":
            content = message.get("content", "")
            parts.append(content if isinstance(content, str) else json.dumps(content, ensure_ascii=False))
    return "\n".join(parts)


CHECKS: list[tuple[str, bool, object]] = []


def check(name: str, condition: bool, detail: object = "") -> None:
    CHECKS.append((name, bool(condition), detail))


def run_mode(engine: V2Engine, mode: str, prompt: str) -> dict:
    with LOCK:
        start = len(REQUESTS)
        dstart = len(DECISIONS)
    ui(engine, {"action": "ask", "prompt": f"[MODE:{mode}] {prompt}"})
    state = wait_done(engine, 90.0)
    tag = f"[MODE:{mode}]"
    with LOCK:
        # The summarizer shares this endpoint, so its compaction request lands in
        # the same recording. It carries no mode tag: every request of the run
        # does, because the tag stays in the transcript. Filtering on the tag
        # keeps the counts about the run itself.
        bodies = [b for b in REQUESTS[start:] if any(
            isinstance(m, dict) and m.get("role") == "user" and tag in str(m.get("content", ""))
            for m in b.get("messages") or [])]
        state["_decisions"] = DECISIONS[dstart:]
    state["_requests"] = bodies
    return state


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    args = parser.parse_args()

    server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    endpoint = f"http://127.0.0.1:{server.server_address[1]}/v1/chat/completions"

    root = Path(tempfile.mkdtemp(prefix="g293-budget-"))
    project = root / "project"
    try:
        shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid", "*.import"))
        with V2Engine(exe=args.exe, project=project, token="g293budget", headless=True, timeout=90.0) as engine:
            print(f"EDITOR_LOG={engine.log_path}", flush=True)
            configure(engine, endpoint, summary_turn=True)

            # --- 1. normal: budget runs out, one extra text-only request ---
            state = run_mode(engine, "summary", "随便做点事然后收尾。")
            bodies = state["_requests"]
            check("summary_request_count", len(bodies) == MAX_STEPS + 1, len(bodies))
            check("summary_no_timeout", not state.get("_timeout", False), state.get("status"))
            check("summary_status", str(state.get("status", "")) == "done:summary", state.get("status"))
            check("summary_steps", int(state.get("step_count", -1)) == MAX_STEPS, state.get("step_count"))
            if len(bodies) == MAX_STEPS + 1:
                first = bodies[0]
                second = bodies[1]
                last = bodies[-1]
                check("first_request_has_tools", bool(first.get("tools")), len(first.get("tools") or []))
                check("first_request_no_wind_down", "步数预算只剩" not in system_text(first), "")
                check("second_request_winds_down", "步数预算只剩 2 步" in system_text(second),
                      {"messages": [len(b.get("messages") or []) for b in bodies],
                       "wind_down": ["步数预算只剩" in system_text(b) for b in bodies],
                       "config": {k: state.get(k) for k in (
                           "max_steps", "wind_down_steps", "step_count", "auto_continue", "status")}})
                # The system prompt at this budget is longer than the window, so
                # ContextBuilder elides its middle. Both the request-scoped
                # directives at the tail (wind-down, context policy) must survive
                # the elision: a plain head cut used to drop them silently.
                check("second_request_keeps_context_policy", "上下文策略" in system_text(second),
                      len(system_text(second)))
                check("last_request_has_no_tools", not (last.get("tools") or []), len(last.get("tools") or []))
                check("last_request_is_wrap_up", "收尾轮" in system_text(last), "")
                check("last_request_keeps_tool_results", any(
                    isinstance(m, dict) and m.get("role") == "tool" for m in last.get("messages", []) or []), "")
            check("summary_text_kept", "本轮总结" in str(state.get("assistant_text", "")), state.get("assistant_text"))
            check("summary_no_dropped_calls", int(state.get("dropped_summary_tool_calls", -1)) == 0,
                  state.get("dropped_summary_tool_calls"))
            check("summary_reports_flags", bool(state.get("summary_only")) is False and
                  int(state.get("wind_down_steps", -1)) == WIND_DOWN and
                  int(state.get("steps_left", -1)) == 0, [state.get("steps_left"), state.get("wind_down_steps")])
            check("summary_has_stop_summary", bool(str(state.get("stop_summary", ""))), state.get("stop_summary"))

            # --- 2. drop: the wrap-up still emits a tool call; it must not run ---
            state = run_mode(engine, "drop", "随便做点事然后收尾。")
            bodies = state["_requests"]
            check("drop_request_count", len(bodies) == MAX_STEPS + 1, len(bodies))
            check("drop_status", str(state.get("status", "")) == "done:summary", state.get("status"))
            check("drop_counts_call", int(state.get("dropped_summary_tool_calls", -1)) == 1,
                  state.get("dropped_summary_tool_calls"))
            check("drop_kept_text", "本轮总结" in str(state.get("assistant_text", "")), state.get("assistant_text"))
            check("drop_no_extra_round", int(state.get("step_count", -1)) == MAX_STEPS, state.get("step_count"))

            # --- 3. nosummary: empty wrap-up still leaves a readable message ---
            state = run_mode(engine, "nosummary", "随便做点事然后收尾。")
            check("nosummary_status", str(state.get("status", "")) == "max_steps", state.get("status"))
            check("nosummary_placeholder", "步数预算已用尽" in str(state.get("assistant_text", "")),
                  state.get("assistant_text"))
            check("nosummary_no_extra_round", int(state.get("step_count", -1)) == MAX_STEPS, state.get("step_count"))

            # --- 4. dsml: markup-only answer becomes a readable budget line ---
            state = run_mode(engine, "dsml", "随便做点事然后收尾。")
            check("dsml_status", str(state.get("status", "")) == "max_steps", state.get("status"))
            text = str(state.get("assistant_text", ""))
            check("dsml_markup_stripped", "DSML" not in text and "<" not in text, text[:120])
            check("dsml_placeholder", "步数预算已用尽" in text, text[:120])
            check("dsml_budget_line", "步数预算用尽" in text and "次工具调用" in text, text[:160])
            requested = state.get("summary_requested_tools") or []
            check("dsml_reports_requested", any("playtest" in str(n) for n in requested), requested)
            check("dsml_no_extra_round", int(state.get("step_count", -1)) == MAX_STEPS, state.get("step_count"))

            # --- 5. dsml_mixed: keep the prose, drop the markup, add the line ---
            state = run_mode(engine, "dsml_mixed", "随便做点事然后收尾。")
            check("mixed_status", str(state.get("status", "")) == "done:summary", state.get("status"))
            text = str(state.get("assistant_text", ""))
            check("mixed_keeps_prose", "文件已经写完" in text, text[:120])
            check("mixed_markup_stripped", "DSML" not in text, text[:120])
            check("mixed_budget_line", "步数预算用尽" in text, text[:160])

            # --- 6. diff: a bare patch is not an answer ---
            state = run_mode(engine, "diff", "随便做点事然后收尾。")
            check("diff_status", str(state.get("status", "")) == "max_steps", state.get("status"))
            text = str(state.get("assistant_text", ""))
            check("diff_patch_dropped", "+++" not in text and "@@" not in text, text[:120])
            check("diff_placeholder", "步数预算已用尽" in text, text[:120])
            check("diff_budget_line", "步数预算用尽" in text, text[:160])

            # --- 7. diff_tail: prose before a patch survives ---
            state = run_mode(engine, "diff_tail", "随便做点事然后收尾。")
            text = str(state.get("assistant_text", ""))
            check("tail_status", str(state.get("status", "")) == "done:summary", state.get("status"))
            check("tail_keeps_prose", "砖块和计分已经能跑" in text, text[:120])
            check("tail_patch_dropped", "@@" not in text, text[:120])

            # --- 8. staged: pending writes are reported, never silently applied ---
            state = run_mode(engine, "staged", "随便写点东西然后收尾。")
            text = str(state.get("assistant_text", ""))
            bodies = state.get("_requests") or []
            check("staged_notice", "会话暂存层" in text and "changes.keep" in text, text[-200:])
            check("staged_names_path", "g293_staged.txt" in text, text[-200:])
            check("staged_not_on_disk", not (project / "g293_staged.txt").exists(),
                  str(project / "g293_staged.txt"))
            check("staged_tool_ran", int(state.get("tool_call_count", -1)) > 0, state.get("tool_call_count"))
            check("staged_request_count", len(bodies) == MAX_STEPS + 1,
                  {"count": len(bodies),
                   "messages": [len(b.get("messages") or []) for b in bodies],
                   "tools": [len(b.get("tools") or []) for b in bodies],
                   "last_user": [str(([m for m in b.get("messages") or [] if m.get("role") == "user"] or [{}])[-1].get("content", ""))[:40] for b in bodies]})

            # --- 9. off: legacy hard stop at exactly max_steps requests ---
            configure(engine, endpoint, summary_turn=False)
            state = run_mode(engine, "off", "随便做点事然后收尾。")
            bodies = state["_requests"]
            check("off_request_count", len(bodies) == MAX_STEPS, len(bodies))
            check("off_status", str(state.get("status", "")) == "max_steps", state.get("status"))
            check("off_no_wrap_up", all("收尾轮" not in system_text(body) for body in bodies), "")
            configure(engine, endpoint, summary_turn=True)
    finally:
        server.shutdown()
        print(f"PROJECT={project}", flush=True)
        if not args.keep:
            shutil.rmtree(root, ignore_errors=True)

    passed = sum(1 for _, ok, _ in CHECKS if ok)
    for name, ok, detail in CHECKS:
        print(f"{'PASS' if ok else 'FAIL'} {name}" + ("" if ok else f" {detail}"), flush=True)
    print(f"G293_RESULT={'PASS' if passed == len(CHECKS) else 'FAIL'} passed={passed} failed={len(CHECKS) - passed}",
          flush=True)
    return 0 if passed == len(CHECKS) else 1


if __name__ == "__main__":
    raise SystemExit(main())
