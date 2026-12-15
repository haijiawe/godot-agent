# -*- coding: utf-8 -*-
"""G236 real-model check: the model authors and runs a playable-slice playtest.

Uses the user's local gateway from EditorSettings. The model must call
playtest.run itself, author wait/input/command steps, add a deterministic
expect assertion, and report the game state back in Chinese.
"""
from __future__ import annotations

import argparse
import json
import re
import shutil
import sys
import tempfile
import time
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "benchmarks"))
from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
parser.add_argument("--headless", action="store_true")
parser.add_argument("--settings-file", type=Path,
                    help="optional Godot editor_settings-*.tres; reads agent/llm/* into memory only")
parser.add_argument("--timeout", type=float, default=240.0)
args = parser.parse_args()

passed = 0
failed = 0


def check(name: str, condition: bool, detail: object = "") -> None:
    global passed, failed
    if condition:
        passed += 1
        print(f"PASS {name}")
    else:
        failed += 1
        print(f"FAIL {name} {detail}")


def ui(engine: V2Engine, payload: dict) -> dict:
    reply = engine.call("agent/ui_command", payload)
    if "error" in reply:
        raise RuntimeError(f"ui_command: {reply['error']}")
    return reply["result"]


def read_llm_options(path: Path) -> dict:
    """Read agent/llm/* from a Godot editor settings file without printing values."""
    text = path.read_text(encoding="utf-8", errors="replace")
    found: dict = {}
    for line in text.splitlines():
        match = re.match(r'^agent/llm/([a-z_]+)\s*=\s*"(.*)"\s*$', line.strip())
        if match:
            found[match.group(1)] = match.group(2).replace('\\"', '"')
    options = {
        "provider": found.get("provider", "custom"),
        "api_style": found.get("api_style", "openai"),
        "endpoint": found.get("endpoint", ""),
        "model": found.get("model", ""),
        "vision_mode": "never",
        "max_steps": 14,
        "cache_enabled": False,
    }
    if found.get("api_key"):
        options["api_key"] = found["api_key"]
    return options


def wait_done(engine: V2Engine, timeout: float) -> tuple[dict, dict]:
    """Return (llm state, last full ui_state); approve T3 playtest calls once."""
    deadline = time.monotonic() + timeout
    approvals = 0
    last_state: dict = {}
    while time.monotonic() < deadline:
        reply = engine.call("agent/ui_state", {})
        last_state = reply.get("result", reply) if isinstance(reply, dict) else {}
        llm = last_state.get("llm", {}) if isinstance(last_state, dict) else {}
        if isinstance(llm, dict) and llm.get("phase") in {"done", "failed"}:
            return llm, last_state
        if isinstance(llm, dict) and llm.get("phase") == "waiting_approval":
            if approvals >= 4:
                return llm, last_state
            approved = ui(engine, {"action": "approve", "reason": "g236 playtest probe"})
            print(f"APPROVED playtest.run attempt={approvals + 1} ok={approved.get('ok', False)}")
            approvals += 1
        time.sleep(0.2)
    return (last_state.get("llm", {}) if isinstance(last_state, dict) else {}), last_state


root = Path(tempfile.mkdtemp(prefix="g236-playtest-model-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g236-playtest", project,
                    ignore=shutil.ignore_patterns(".godot", "*.uid"))
    with V2Engine(exe=args.exe, project=project, token="g236model", headless=args.headless) as engine:
        print(f"EDITOR_LOG={engine.log_path}")
        state = engine.call("agent/ui_state", {})["result"]["llm"]
        if args.settings_file:
            options = read_llm_options(args.settings_file)
            check("editor settings file provides endpoint and model",
                  bool(options.get("endpoint")) and bool(options.get("model")),
                  {"endpoint": options.get("endpoint", ""), "model": options.get("model", "")})
            ui(engine, {"action": "configure", "options": options})
            state = engine.call("agent/ui_state", {})["result"]["llm"]
        check("model is configured", bool(state.get("configured", False)),
              {k: state.get(k) for k in ("configured", "endpoint", "model", "status", "last_error")})
        if not state.get("configured", False):
            # No model on this machine: the whole probe is about what a real model
            # does, so there is nothing to verify. Say so instead of failing, and let
            # the runner count it as skipped rather than green.
            print("G236_PLAYTEST_MODEL=BLOCKED reason=model_not_configured")
            print("PROBE_SKIP=no model configured (real-model acceptance cannot run)")
            sys.exit(0)

        started = ui(engine, {
            "action": "ask",
            "prompt": (
                "请完成一次任务层的可玩切片验收，不要只写计划，也不要用桌面键鼠。"
                "不要读取项目文件，不要调用 project.acceptance 或 workspace.*；"
                "如果某个工具还没加载，先用 tool_search 查询它。"
                "第一步用 task.plan 建计划：步骤 tool 填 playtest.run，intent 写运行切片，"
                "acceptance 写“金币收齐并到达终点”。"
                "第二步用 playtest.run 实际运行场景 res://main.tscn：先执行游戏命令 playtest_reset；"
                "按住 ui_right 动作 4000 毫秒；松开；最后执行游戏命令 playtest_state，"
                "并断言 coins=3、at_goal=true、done=true。"
                "第三步必须实际调用 task.verify，把该 playtest 的成功调用作为证据，让任务进入 done；"
                "不要只在回复里描述这一步。"
                "完成后用一句简体中文报告金币数、是否到达终点和任务状态。"
            ),
        })
        check("real ask starts", bool(started.get("ok", False)), started)
        final, full = wait_done(engine, args.timeout)
        text = str(final.get("assistant_text", ""))
        cards = full.get("cards", [])
        tool_cards = [card for card in cards
                      if isinstance(card, dict) and card.get("tool") == "playtest.run"]
        last_card = tool_cards[-1] if tool_cards else {}
        step_args = last_card.get("args", {}) if isinstance(last_card, dict) else {}
        steps = step_args.get("steps", []) if isinstance(step_args, dict) else []
        tool_names = [str(card.get("tool", "")) for card in cards
                      if isinstance(card, dict) and card.get("kind") == "tool"]
        if failed:
            for card in cards:
                if isinstance(card, dict) and card.get("kind") == "tool":
                    print("TOOL_CARD=" + json.dumps({
                        "tool": card.get("tool"),
                        "status": card.get("status"),
                        "args": card.get("args"),
                        "content": card.get("content"),
                        "call_id": card.get("call_id"),
                    }, ensure_ascii=False)[:1500])

        check("real playtest turn reaches done", final.get("phase") == "done", final)
        check("real model called a tool", int(final.get("tool_call_count", 0)) >= 1, final)
        check("real model planned a task", "task.plan" in tool_names, tool_names)
        check("real model called playtest.run", bool(tool_cards), cards[-8:])
        check("real model verified the task", "task.verify" in tool_names, tool_names)
        check("playtest.run succeeded", last_card.get("status") == "ok", last_card)
        check("real model authored at least four steps", len(steps) >= 4, step_args)

        command_steps = [step for step in steps if isinstance(step, dict) and step.get("type") == "command"]
        commands = [str(step.get("command", "")) for step in command_steps]
        check("model reset the slice", "playtest_reset" in commands, commands)
        check("model queried state", "playtest_state" in commands, commands)
        state_step = next((step for step in command_steps if step.get("command") == "playtest_state"), {})
        expect = state_step.get("expect", {}) if isinstance(state_step, dict) else {}
        check("model asserted coins", int(expect.get("coins", -1)) == 3, expect)
        check("model asserted goal", expect.get("at_goal") is True, expect)
        check("model asserted done", expect.get("done") is True, expect)
        check("model used the right-facing action",
              any(isinstance(step, dict) and step.get("type") == "input" and
                  str(step.get("action", step.get("key", ""))) == "ui_right" for step in steps),
              steps)

        plan = final.get("plan", {})
        for card in cards:
            if isinstance(card, dict) and card.get("tool") == "task.verify":
                print("VERIFY_CARD=" + json.dumps({
                    "status": card.get("status"),
                    "args": card.get("args"),
                    "content": card.get("content"),
                    "call_id": card.get("call_id"),
                }, ensure_ascii=False)[:1500])
        check("task plan exists", int(plan.get("step_count", 0)) >= 1, plan)
        check("model task reaches done", plan.get("state") == "done", plan)
        check("task acceptance passed", int(plan.get("acceptance_passed", 0)) >= 1, plan)
        check("real model reported three coins", "3" in text and ("金币" in text or "coin" in text.lower()), text)
        check("real model reported the goal",
              any(word in text for word in ("到达", "终点", "goal", "at_goal")), text)
        check("real playtest turn has no error", not str(final.get("last_error", "")).strip(), final.get("last_error"))
        if text:
            print("MODEL_TEXT=" + text.replace("\\n", " ")[:500])
        print("PLAYTEST_CARD=" + json.dumps(last_card, ensure_ascii=False)[:1200])
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"G236_PLAYTEST_MODEL={'PASS' if failed == 0 else 'FAIL'} checks={passed + failed} failed={failed}")
sys.exit(0 if failed == 0 else 1)
