#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""引擎内 LLM 的视觉闭环验收：模型能不能真的"看见"截图，以及多视角/不发光图两条支路。

与 llm_e2e.py 的分工：
  llm_e2e.py  —— 外部客户端循环，验"模型会不会用工具"；
  本脚本      —— 引擎内 agent.llm.* 循环，验"截图有没有作为图片进请求体"。

判据不看模型自述：
  A. vision_mode=auto：images_sent >= 1、render.screenshot 成功、模型答出只在
     像素里的橙色球；
  B. 固定视角：top/front/right/back 四张图都能打开、互不相同、save_to 文件存在
     且 PNG 头正确、截图后编辑器相机恢复原样；
  C. vision_mode=never：截图工具仍成功，但 images_sent == 0（图没有进请求体）。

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
import base64
import hashlib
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
VIEWS = ("top", "front", "right", "back")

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
NEVER_PROMPT = (
    "先用 render_screenshot 截一张当前视口，然后回答：画面里那个悬空的球是什么颜色？"
    "如果你看不到图，就只回答“看不到”。"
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


def tool_call(rpc: JsonRpcClient, name: str, args: dict) -> dict:
    return rpc.call("tools.call", {"name": name, "args": args})


def camera_state(rpc: JsonRpcClient) -> dict:
    res = tool_call(rpc, "editor_ui.viewport.camera.get",
                    {"filter": {"space": "3d", "viewport_index": 0}})
    if not res.get("ok"):
        return {}
    viewports = (res.get("result") or {}).get("viewports") or []
    return viewports[0] if viewports else {}


def camera_key(cam: dict) -> tuple:
    return (tuple(cam.get("position") or []), cam.get("x_rotation"), cam.get("y_rotation"),
            cam.get("distance"), bool(cam.get("orthogonal")))


def run_agent(rpc: JsonRpcClient, prompt: str, vision_mode: str, timeout: float) -> dict:
    cfg = rpc.call("agent.llm.config", {
        "vision_mode": vision_mode,
        "max_images_per_step": 4,
    })
    print(f"  llm.config: vision_mode={cfg.get('config', {}).get('vision_mode')} "
          f"max_images_per_step={cfg.get('config', {}).get('max_images_per_step')}")
    started = rpc.call("agent.llm.start", {"prompt": prompt, "allow_danger": False})
    print(f"  llm.start: run_id={started.get('run_id')} steps={started.get('steps')}")

    deadline = time.monotonic() + timeout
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
    return state


def shot_ok(state: dict) -> bool:
    return any(
        "render.screenshot" in str(e.get("text", "")) and "ok" in str(e.get("text", ""))
        for e in (state.get("transcript") or []) if e.get("kind") == "tool"
    )


def check_views(rpc: JsonRpcClient) -> list[tuple[str, bool]]:
    checks: list[tuple[str, bool]] = []
    before = camera_state(rpc)
    digests: dict[str, str] = {}
    saves_ok = True
    png_ok = True
    for view in VIEWS:
        res = tool_call(rpc, "render.screenshot", {
            "viewport": "editor", "view": view, "format": "png", "max_width": 320,
            "save_to": f"user://vision_{view}.png",
        })
        ok = bool(res.get("ok"))
        val = res.get("result") or {}
        raw = b""
        if ok:
            try:
                raw = base64.b64decode(val.get("base64", ""))
            except Exception:  # noqa: BLE001
                raw = b""
        nonempty = ok and len(raw) > 0
        checks.append((f"固定视角 {view} 截图非空", nonempty))
        if nonempty:
            digests[view] = hashlib.sha256(raw).hexdigest()
        saves_ok = saves_ok and bool(val.get("saved_to")) and int(val.get("saved_bytes") or 0) > 0
        if not ok:
            print(f"    {view} failed: {json.dumps(res.get('error'), ensure_ascii=False)}")

        rd = tool_call(rpc, "fs.read", {"path": f"user://vision_{view}.png"})
        rd_val = rd.get("result") or {}
        if rd.get("ok") and rd_val.get("encoding") == "base64":
            file_bytes = base64.b64decode(rd_val.get("content", ""))
        else:
            file_bytes = b""
        png_ok = png_ok and file_bytes[:8] == b"\x89PNG\r\n\x1a\n"
    checks.append(("四个固定视角 save_to 文件都写成功", saves_ok))
    checks.append(("四个固定视角文件都是 PNG", png_ok))
    checks.append(("四个固定视角画面互不相同", len(set(digests.values())) == len(VIEWS)))
    after = camera_state(rpc)
    checks.append(("固定视角截图后相机恢复原状态", bool(before) and camera_key(before) == camera_key(after)))
    return checks


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--engine", required=True, help="自建引擎 exe（带 agenthost 模块）")
    ap.add_argument("--project", default=str(HERE.parent.parent / "examples" / "demo-project"))
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=4199)
    ap.add_argument("--base-url", default="http://127.0.0.1:3425/v1/chat/completions")
    ap.add_argument("--key", default="magpie")
    ap.add_argument("--model", default="auto/deepseek-v4.1-flash")
    ap.add_argument("--timeout", type=float, default=240.0, help="单轮 agent 任务的上限（秒）")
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
    checks: list[tuple[str, bool]] = []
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

        print("\n=== B. 固定视角与 save_to（不经过模型）===")
        checks.extend(check_views(rpc))

        print("\n=== A. vision_mode=auto：图片必须进请求体 ===")
        auto_state = run_agent(rpc, PROMPT, "auto", args.timeout)
        print(f"  images_sent = {auto_state.get('images_sent')}")
        print(f"  steps       = {auto_state.get('step')}/{auto_state.get('max_steps')}")
        print(f"  error       = {auto_state.get('error')}")
        print(f"  final_text  = {auto_state.get('final_text')}")
        final_text = str(auto_state.get("final_text") or "")
        saw_color = any(w in final_text for w in ("橙", "橘", "orange", "Orange"))
        checks.extend([
            ("A 任务跑完（没有 error）", not auto_state.get("error") and not auto_state.get("running")),
            ("A 截图工具成功执行", shot_ok(auto_state)),
            ("A 图片真的发给了模型（images_sent >= 1）", int(auto_state.get("images_sent") or 0) >= 1),
            ("A 模型答出了只在像素里的信息（橙色球）", saw_color),
        ])

        print("\n=== C. vision_mode=never：截图成功但不发图 ===")
        never_state = run_agent(rpc, NEVER_PROMPT, "never", args.timeout)
        print(f"  images_sent = {never_state.get('images_sent')}")
        print(f"  steps       = {never_state.get('step')}/{never_state.get('max_steps')}")
        print(f"  error       = {never_state.get('error')}")
        print(f"  final_text  = {never_state.get('final_text')}")
        checks.extend([
            ("C 截图工具仍成功执行", shot_ok(never_state)),
            ("C 没有任何图片进请求体（images_sent == 0）", int(never_state.get("images_sent") or 0) == 0),
        ])

        print("\n=== 结果 ===")
        failed = 0
        for name, ok in checks:
            print(f"  {'PASS' if ok else 'FAIL'}  {name}")
            failed += 0 if ok else 1
        print(f"  合计 {len(checks)} 条，失败 {failed} 条")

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
