#!/usr/bin/env python3
"""G295: a machine-checkable acceptance contract.

The G293/G294 real-model runs exposed a compliance blind spot that no amount of
extra prose fixes: the model registered `breakout_state`, self-tested with
`breakout_state`, and its own playtest passed while the harness looked for
`playtest_state` and saw nothing. A model cannot be trusted to grade itself
against a spec it re-invented.

So the project can ship a contract at res://.agent/acceptance.json and three
places read it:

1. `project.acceptance action=read|check` — the model can read the definition of
   done and run the same static checks before summarising.
2. `playtest.run` — refuses a command step whose name the contract does not
   declare (the exact G293 mistake), naming the accepted commands.
3. the LLM turn gate — a final answer is checked before the turn is allowed to
   end; violations go back as a Chinese user message, bounded by
   max_acceptance_retries, and the turn ends as `done:acceptance_unmet` rather
   than pretending success.

The fake provider here always returns a plain final answer, so every assertion
is about the gate, not about a real model.
"""

from __future__ import annotations

import argparse
import json
import shutil
import sys
import tempfile
import time
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "benchmarks"))
sys.path.insert(0, str(REPO / "tests"))
from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402
from g294_truncation import FakeProvider  # noqa: E402

FAILING_CONTRACT = {
    "name": "breakout",
    "files": ["breakout/main.tscn"],
    "main_scene": "res://breakout/main.tscn",
    "commands": ["playtest_state"],
}

REGISTER_OK = """extends Node

func _ready() -> void:
\tif Engine.has_singleton("AgentHost"):
\t\tEngine.get_singleton("AgentHost").register_command("playtest_state", Callable(self, "_state"))

func _state() -> Dictionary:
\treturn {"score": 0, "bricks_left": 24, "paddle_x": 0.0, "ball_x": 0.0, "ball_y": 0.0, "state": "playing"}
"""

REGISTER_WRONG = REGISTER_OK.replace("playtest_state", "breakout_state")


def chinese(text: str) -> bool:
    return any("\u4e00" <= ch <= "\u9fff" for ch in text)


def call_raw(engine: V2Engine, name: str, args: dict, *, dry_run: bool = False) -> dict:
    reply = engine.call("tools/call", {"name": name, "arguments": args, "dry_run": dry_run})
    if "error" in reply:
        return {"ok": False, "code": "jsonrpc", "message": str(reply["error"]), "data": {}}
    return reply["result"]["structuredContent"]


def write_contract(project: Path, contract: dict) -> None:
    target = project / ".agent" / "acceptance.json"
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_text(json.dumps(contract, ensure_ascii=False, indent=2), encoding="utf-8")


def new_project(prefix: str) -> Path:
    root = Path(tempfile.mkdtemp(prefix=prefix))
    project = root / "project"
    shutil.copytree(REPO / "tests" / "fixtures" / "g291-breakout-start", project,
                    ignore=shutil.ignore_patterns(".godot", "*.uid"))
    return project


def ui(engine: V2Engine, payload: dict) -> dict:
    reply = engine.call("agent/ui_command", payload)
    if "error" in reply:
        raise RuntimeError(f"ui_command failed: {reply['error']} payload={payload}")
    return reply["result"]


def llm_state(engine: V2Engine) -> dict:
    reply = engine.call("agent/ui_state", {})
    if "error" in reply:
        raise RuntimeError(f"ui_state failed: {reply['error']}")
    value = reply["result"].get("llm", {})
    return value if isinstance(value, dict) else {}


def wait_done(engine: V2Engine, timeout: float) -> dict:
    deadline = time.monotonic() + timeout
    last: dict = {}
    while time.monotonic() < deadline:
        last = llm_state(engine)
        if str(last.get("phase", "")) in {"done", "failed"}:
            return last
        time.sleep(0.25)
    last["_timeout"] = True
    return last


def run_gate_case(exe: Path, name: str, contract: dict | None, *, max_retries: int,
                  registration: str = "") -> tuple[list[str], dict, FakeProvider]:
    failures: list[str] = []
    project = new_project(f"g295-gate-{name}-")
    if contract is not None:
        write_contract(project, contract)
    if registration:
        (project / "main.gd").write_text(registration, encoding="utf-8")
    provider = FakeProvider(["stop"] * 8)
    final: dict = {}
    try:
        with V2Engine(exe=exe, project=project, token=f"g295{name}"[:12], timeout=90.0) as engine:
            print(f"EDITOR_LOG[{name}]={engine.log_path}")
            configured = ui(engine, {
                "action": "configure",
                "options": {
                    "endpoint": provider.endpoint,
                    "model": "fake/acceptance",
                    "api_key": "test",
                    "api_style": "openai",
                    "vision_mode": "never",
                    "max_steps": 4,
                    "max_tokens": 2048,
                    "context_tokens": 8192,
                    "auto_continue": True,
                    "summary_turn": False,
                    "timeout_sec": 30,
                    "acceptance_gate": True,
                    "max_acceptance_retries": max_retries,
                },
            })
            if not configured.get("ok", False):
                failures.append(f"{name}: configure failed {configured}")
            started = ui(engine, {"action": "ask", "prompt": "做完就总结，不要改代码"})
            if not started.get("ok", False):
                failures.append(f"{name}: ask failed {started}")
            final = wait_done(engine, 90.0)
    finally:
        provider.close()
    return failures, final, provider


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    args = parser.parse_args()

    failures: list[str] = []
    checks = 0

    def check(name: str, condition: bool, detail: object = "") -> None:
        nonlocal checks
        checks += 1
        if not condition:
            failures.append(f"{name}: {detail}")
        print(("PASS " if condition else "FAIL ") + name + ("" if condition else f" -> {detail}"))

    # ---- Part 1: the tool, against a real project on disk -------------------
    project = new_project("g295-tool-")
    try:
        with V2Engine(exe=args.exe, project=project, token="g295tool", timeout=60.0) as engine:
            print(f"EDITOR_LOG[tool]={engine.log_path}")

            absent_read = call_raw(engine, "project.acceptance", {"action": "read"})
            data = absent_read.get("data", {})
            check("read_absent_present", data.get("present") is False, data)
            check("read_absent_hint", chinese(str(data.get("hint", ""))), data.get("hint"))

            absent_check = call_raw(engine, "project.acceptance", {"action": "check"})
            data = absent_check.get("data", {})
            check("check_absent_ok", data.get("ok") is True and data.get("present") is False, data)

            write_contract(project, FAILING_CONTRACT)
            read = call_raw(engine, "project.acceptance", {"action": "read"})
            data = read.get("data", {})
            contract = data.get("contract", {}) if isinstance(data.get("contract"), dict) else {}
            check("read_contract_commands", contract.get("commands") == ["playtest_state"], data)

            checked = call_raw(engine, "project.acceptance", {"action": "check"})
            data = checked.get("data", {})
            codes = {v.get("code") for v in data.get("violations", []) if isinstance(v, dict)}
            check("check_reports_three_kinds",
                  {"file_missing", "main_scene_mismatch", "command_missing"} <= codes, codes)
            fixes = [str(v.get("fix", "")) for v in data.get("violations", []) if isinstance(v, dict)]
            check("check_fixes_are_chinese", bool(fixes) and all(chinese(f) for f in fixes), fixes)
            check("check_not_ok", data.get("ok") is False and int(data.get("errors", 0)) >= 3, data)

            # A near-miss name must be named in the violation, not silently pass.
            (project / "main.gd").write_text(REGISTER_WRONG, encoding="utf-8")
            miss = call_raw(engine, "project.acceptance", {"action": "check"})
            miss_violations = [v for v in miss.get("data", {}).get("violations", [])
                               if isinstance(v, dict) and v.get("code") == "command_missing"]
            check("wrong_name_still_missing", bool(miss_violations), miss_violations)
            check("wrong_name_named_in_fix",
                  any("breakout_state" in str(v.get("fix", "")) for v in miss_violations), miss_violations)

            # Fix the name, drop the scene requirements: the contract passes.
            (project / "main.gd").write_text(REGISTER_OK, encoding="utf-8")
            write_contract(project, {"commands": ["playtest_state"]})
            passed = call_raw(engine, "project.acceptance", {"action": "check"})
            data = passed.get("data", {})
            check("satisfied_ok", data.get("ok") is True and int(data.get("errors", 0)) == 0, data)
            check("satisfied_found_commands",
                  data.get("commands_found") == ["playtest_state"], data.get("commands_found"))

            # playtest.run preflight: the invented name is refused before a game
            # is started, and the error names the accepted commands.
            refused = call_raw(engine, "playtest.run", {
                "steps": [{"type": "command", "command": "breakout_state"}],
                "timeout_ms": 3000,
            })
            refused_data = refused.get("data", {})
            check("preflight_refused", refused.get("code") == "invalid_params", refused)
            check("preflight_required_commands",
                  refused_data.get("required_commands") == ["playtest_state"], refused_data)
            check("preflight_unknown_commands",
                  refused_data.get("unknown_commands") == ["breakout_state"], refused_data)
            check("preflight_fix_chinese", chinese(str(refused_data.get("fix", ""))), refused_data)

            refused_dry = call_raw(engine, "playtest.run", {
                "steps": [{"type": "command", "command": "breakout_state"}],
            }, dry_run=True)
            check("preflight_dry_run_also_refused",
                  refused_dry.get("code") == "invalid_params", refused_dry)

            bogus = call_raw(engine, "project.acceptance", {"action": "nope"})
            check("bogus_action_allowed",
                  bogus.get("code") == "invalid_params"
                  and bogus.get("data", {}).get("allowed") == ["read", "check"], bogus)
    except RuntimeError as error:
        failures.append(f"tool: {error}")

    # ---- Part 2: the turn gate ---------------------------------------------
    case_failures, final, provider = run_gate_case(
        args.exe, "blocked", {"commands": ["playtest_state"]}, max_retries=1)
    failures.extend(case_failures)
    check("gate_blocked_requests", len(provider.requests) == 2, len(provider.requests))
    tail = ""
    if len(provider.requests) >= 2:
        messages = provider.requests[1].get("messages") or []
        tail = str((messages[-1] or {}).get("content", "")) if messages else ""
    check("gate_nudge_is_user_message", tail.startswith("现在不能收尾"), tail[:120])
    check("gate_nudge_lists_fix", "playtest_state" in tail and "修法" in tail, tail[:300])
    check("gate_blocked_status", final.get("status") == "done:acceptance_unmet", final.get("status"))
    check("gate_blocked_retries", int(final.get("acceptance_retries", -1)) == 1, final)
    check("gate_blocked_ok_flag", int(final.get("acceptance_ok", -1)) == 0, final)
    check("gate_blocked_tail",
          "验收契约仍未通过" in str(final.get("assistant_text", "")), final.get("assistant_text"))
    check("gate_not_timeout", not final.get("_timeout"), final)

    case_failures, final, provider = run_gate_case(
        args.exe, "passed", {"commands": ["playtest_state"]}, max_retries=1,
        registration=REGISTER_OK)
    failures.extend(case_failures)
    check("gate_passed_requests", len(provider.requests) == 1, len(provider.requests))
    check("gate_passed_status", str(final.get("status", "")).startswith("done"), final.get("status"))
    check("gate_passed_flag", int(final.get("acceptance_ok", -1)) == 1, final.get("acceptance_ok"))
    check("gate_passed_no_nudge",
          all("现在不能收尾" not in json.dumps(request.get("messages") or [], ensure_ascii=False)
              for request in provider.requests), "a nudge reached a passing run")

    case_failures, final, provider = run_gate_case(args.exe, "absent", None, max_retries=1)
    failures.extend(case_failures)
    check("gate_absent_requests", len(provider.requests) == 1, len(provider.requests))
    check("gate_absent_status", str(final.get("status", "")).startswith("done"), final.get("status"))
    check("gate_absent_flag", int(final.get("acceptance_ok", 0)) == -1, final.get("acceptance_ok"))

    print(f"G295_ACCEPTANCE passed={checks - len(failures)} total={checks}")
    return 0 if not failures else 1


if __name__ == "__main__":
    sys.exit(main())
