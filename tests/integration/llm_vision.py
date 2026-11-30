#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""引擎内 LLM 的视觉闭环验收：模型能不能真的"看见"截图。

与 llm_e2e.py 的分工：
  llm_e2e.py  —— 外部客户端循环，验"模型会不会用工具"；
  本脚本      —— 引擎内 agent.llm.* 循环，验"截图有没有作为图片进请求体"。

判据不看模型自述：
  1. agent.llm.state 的 images_sent >= 1 —— 图片块确实发出去过；
  2. transcript 里有 render.screenshot 的成功记录；
  3. 最终回答里出现"橙/橘/orange" —— demo 场景中央悬空球是橙色，这个信息
     只在像素里，文本回包给不出。模型答对说明它真的看到了图。

为什么必须开窗口（不能 --headless）：
  headless 没有渲染输出，render.screenshot 会按契约回 precondition_failed
  （docs/16 §7.9 一类的已知行为）。本脚本用 STARTUPINFO 把窗口最小化，
  跑完 taskkill /T 收尸。

用法：
    python llm_vision.py --key magpie --base-url http://127.0.0.1:3425/v1/chat/completions \
        --model auto/deepseek-v4.1-flash --engine <自建引擎 exe 的绝对路径>
"""

from __future__ import annotations

import argparse
import json
import os
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path

for _stream in (sys.stdout, sys.stderr):
    try:
        _stream.reconfigure(encoding="utf-8")
    except (AttributeError, OSError):
        pass

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

from ws_client import JsonRpcClient, RpcError, WSClient  # noqa: E402

PROTOCOL_VERSION = "1"

# specs/capabilities.toml [profiles.editor] 的全集。agent.llm.start 要求发起方
# 至少有一个写/危险能力位；这里全要，才能把 render.screenshot 放进工具列表。
EDITOR_CAPS = [
    "scene.read", "resource.read", "fs.read", "render.read",
    "script.read", "engine.read", "editor.ui.read",
    "scene.write", "resource.write", "fs.write", "editor.scene", "editor.select",
    "editor.undo", "undo.inspect", "editor.ui.write",
]

PROMPT = (
    "先用 render_screenshot 截一张当前视口，然后回答：画面里那个悬空的球是什么颜色？"
    "只回答颜色，不要解释。"
)


def wait_port(host: str, port: int, timeout: float, proc: subprocess.Popen) -> bool:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if proc.poll() is not None:
            return False
        try:
            with socket.create_connection((host, port), timeout=1.0):
                return True
        except OSError:
            time.sleep(0.5)
    return False


def kill_tree(pid: int) -> None:
    subprocess.run(["taskkill", "/PID", str(pid), "/T", "/F"],
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--engine", required=True, help="自建引擎 exe（带 agenthost 模块）")
    ap.add_argument("--project", default=str(HERE.parent.parent / "examples" / "demo-project"))
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=4199)
    ap.add_argument("--base-url", default="http://127.0.0.1:3425/v1/chat/completions")
    ap.add_argument("--key", default="magpie")
    ap.add_argument("--model", default="auto/deepseek-v4.1-flash")
    ap.add_argument("--timeout", type=float, default=240.0, help="整轮 agent 任务的上限（秒）")
    ap.add_argument("--keep", action="store_true", help="跑完不杀引擎（调试用）")
    args = ap.parse_args()

    exe = Path(args.engine)
    project = Path(args.project)
    if not exe.is_file():
        print(f"引擎不存在：{exe}", file=sys.stderr)
        return 2
    if not (project / "project.godot").is_file():
        print(f"工程不存在：{project}", file=sys.stderr)
        return 2

    log_fd, log_name = tempfile.mkstemp(prefix="agenthost-vision-", suffix=".log")
    log_path = Path(log_name)
    log_file = os.fdopen(log_fd, "w+", encoding="utf-8", errors="replace")

    cmd = [
        str(exe), "--editor", "--path", str(project), str(project / "main.tscn"),
        "--agent-port", str(args.port), "--agent-token", "dev", "--agent-write",
    ]
    print("=== 起引擎（窗口最小化）===")
    print("  " + " ".join(f'"{c}"' if " " in c else c for c in cmd))

    proc: subprocess.Popen | None = None
    try:
        startupinfo = None
        if os.name == "nt":
            startupinfo = subprocess.STARTUPINFO()
            startupinfo.dwFlags |= subprocess.STARTF_USESHOWWINDOW
            startupinfo.wShowWindow = 6  # SW_MINIMIZE
        proc = subprocess.Popen(cmd, stdout=log_file, stderr=subprocess.STDOUT,
                                cwd=str(project), startupinfo=startupinfo)

        if not wait_port(args.host, args.port, 120.0, proc):
            print("引擎端口没起来；日志尾部：")
            print(log_path.read_text(encoding="utf-8", errors="replace")[-4000:])
            return 1
        print("  端口就绪")

        ws = WSClient(args.host, args.port, timeout=30.0)
        ws.connect()
        rpc = JsonRpcClient(ws, default_timeout_ms=30000)

        hello = rpc.call("agent.hello", {
            "protocol_version": PROTOCOL_VERSION,
            "client_name": "dsh-vision-test",
            "client_version": "0.1.0",
            "requested_capabilities": EDITOR_CAPS,
            "token": "dev",
        })
        print(f"  hello: mode={hello.get('mode')} caps={len(hello.get('capabilities') or [])}")

        cfg = rpc.call("agent.llm.config", {
            "endpoint": args.base_url,
            "model": args.model,
            "api_key": args.key,
            "max_steps": 8,
            "timeout_sec": 120,
        })
        print(f"  llm.config: configured={cfg.get('config', {}).get('configured')}")

        started = rpc.call("agent.llm.start", {"prompt": PROMPT, "allow_danger": False})
        print(f"  llm.start: run_id={started.get('run_id')} steps={started.get('steps')}")

        deadline = time.monotonic() + args.timeout
        last_lines = 0
        state: dict = {}
        while time.monotonic() < deadline:
            state = rpc.call("agent.llm.state", {"limit": 200})
            transcript = state.get("transcript") or []
            for entry in transcript[last_lines:]:
                print(f"    [{entry.get('kind')}] {str(entry.get('text'))[:200]}")
            last_lines = len(transcript)
            if not state.get("running"):
                break
            time.sleep(1.0)

        print("\n=== 结果 ===")
        print(f"  images_sent = {state.get('images_sent')}")
        print(f"  steps       = {state.get('step')}/{state.get('max_steps')}")
        print(f"  error       = {state.get('error')}")
        print(f"  final_text  = {state.get('final_text')}")

        transcript = state.get("transcript") or []
        shot_ok = any(
            "render.screenshot" in str(e.get("text", "")) and "ok" in str(e.get("text", ""))
            for e in transcript if e.get("kind") == "tool"
        )
        final_text = str(state.get("final_text") or "")
        saw_color = any(w in final_text for w in ("橙", "橘", "orange", "Orange"))

        checks = [
            ("任务跑完（没有 error）", not state.get("error") and not state.get("running")),
            ("截图工具成功执行", shot_ok),
            ("图片真的发给了模型（images_sent >= 1）", int(state.get("images_sent") or 0) >= 1),
            ("模型答出了只在像素里的信息（橙色球）", saw_color),
        ]
        failed = 0
        for name, ok in checks:
            print(f"  {'PASS' if ok else 'FAIL'}  {name}")
            failed += 0 if ok else 1

        if failed:
            print("\n引擎日志尾部：")
            print(log_path.read_text(encoding="utf-8", errors="replace")[-4000:])
        return 0 if failed == 0 else 1
    except (RpcError, OSError) as exc:
        print(f"\nRPC/连接失败：{exc}", file=sys.stderr)
        print(log_path.read_text(encoding="utf-8", errors="replace")[-4000:])
        return 1
    finally:
        log_file.close()
        if proc is not None and not args.keep:
            kill_tree(proc.pid)
        print(f"\n引擎日志：{log_path}")


if __name__ == "__main__":
    sys.exit(main())
