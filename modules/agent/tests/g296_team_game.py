#!/usr/bin/env python3
"""G296 — let the project's *team* build the game and verify it itself.

G291..G295 let one agent loop do everything and let the harness own the
acceptance contract. That proves the tool surface works, but not the thing the
team feature exists for: a lead that delegates, members that write, a QA member
that runs the game, and the lead re-verifying before it reports.

This driver adds no design help. It writes only `.agent/team_policy.json` (the
project's team preset), relays one Chinese brief, and acts as the human approval
proxy. Everything else — the acceptance contract, the file layout, the playtest,
the screenshots, the fixes — has to come from the team. Verification stays
outside: the same 14 checks as G291 read the finished project, start a fresh
game process and sample pixels.
"""

from __future__ import annotations

import argparse
import json
import shutil
import socket
import sys
import tempfile
import time
import urllib.parse
from pathlib import Path

sys.stdout.reconfigure(encoding="utf-8")
sys.stderr.reconfigure(encoding="utf-8")

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "tests"))
sys.path.insert(0, str(REPO / "benchmarks"))

from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402
from g291_agent_game import find_chat_store, verify  # noqa: E402

TEAM_POLICY = {
    "version": 1,
    "preset": "godot-game-team",
    "default_role": "orchestrator",
}

SMOKE_BRIEF = """这个工程只有 project.godot，没有场景也没有脚本。

先别写任何文件。请用团队方式做一次勘察：
1. 用 agent.team action=catalog 看一遍岗位；
2. 派一个只读成员（比如 designer 或 qa）检查工程目录和 project.godot，让它用自己的话汇报看到了什么；
3. 等它结束后，用中文总结：你派了谁、它汇报了什么、你有没有自己核对。

只读，不要改文件。"""

TEAM_BRIEF = """这个工程配了游戏研发团队（.agent/team_policy.json），请按团队方式从零做一个可玩的 2D 打砖块（Breakout）。所有代码和场景都必须由团队用工具落盘。

团队规则：
- 你是制作人（orchestrator）：先 agent.team catalog 看岗位，再 spawn 或 enqueue 派工；成员默认只读，写权限要在派工时显式授权（write / write_tools / write_paths）。
- 成员的写调用会停下来等你批准：你必须用 agent.team action=approve 逐次批准，不要假装它已经写完。
- 程序（godot 或 program-lead）负责工程配置、场景与脚本；测试（qa）负责跑游戏、读状态、截图；不要让同一个成员既写又自测。
- 执行类岗位默认只读：派 qa 去跑 playtest 时，spawn 必须给 write=true，write_tools 里放 playtest.run（要截图再加 runtime.capture），否则它只能静态看文件。
- 你自己在收尾前必须独立跑一次 playtest.run 复验，不能只看成员说"通过了"。

玩法规格（必须精确满足）：
1. 画面 960×540，主场景 res://breakout/main.tscn，脚本 res://breakout/ 下（可拆多个）；把 application/run/main_scene 设为该场景。
2. 顶部 HUD 用中文显示「分数 N · 砖块 M」，居中或左上，字号 ≥ 20。
3. 挡板：底部 96×14，y≈500；用内置动作 ui_left / ui_right 左右移动，速度 ≥ 250 px/s，限制在画面内。
4. 球：半径 6，从挡板上方以斜 45° 出发，速度 ≥ 220 px/s；碰到左右墙、顶部、挡板、砖块都反弹，落到 y>540 判负。
5. 砖块：4 行 × 6 列 = 24 块，每块 120×24、间距 8，从 y≈70 开始居中；球碰到哪块哪块消失、分数 +10、球反弹。
6. 状态机：playing / win（砖块清零）/ lose（球落底）；win 或 lose 时画面中央显示「胜利」或「失败」，并停止球运动。
7. 必须注册可脚本化验收命令：游戏根脚本在 _ready 里检查 Engine.has_singleton("AgentHost")，有则 register_command("playtest_state", {}, func() -> Dictionary: return {...}) —— 这个 API 是 3 个参数（名字 / schema / 回调），只传两个会报 `Invalid call ... Expected 3 argument(s)`。返回 {score:int, bricks_left:int, paddle_x:float, ball_x:float, ball_y:float, state:String}。
8. 验收由团队自己负责：qa 必须用 playtest.run 启动游戏、等 ≥ 90 帧、读 playtest_state、按住 ui_right ≥ 40 帧再松开、再读状态、capture 截图；断言挡板 x 增大、球位置变化、砖块数 ≤ 24。

开工前先把上面可机器检查的部分写成 res://.agent/acceptance.json（files / main_scene / commands / source_regex 这几类键，命令名逐字写 playtest_state），收尾前用 project.acceptance action=check 自查必须 0 error。这份契约由你写，不是别人给的。

写文件/存场景的回包如果出现 staged=true、written=false 或 saved=false，按回包里的 next 字段调 changes.keep，不要靠点界面按钮。

最后用中文总结：成员分工、每个成员的证据（它跑了什么、结果是什么）、你自己复验得到的 playtest_state 值。"""

BRIEFS = {"team": TEAM_BRIEF, "smoke": SMOKE_BRIEF}


def ui(engine: V2Engine, payload: dict) -> dict:
    reply = engine.call("agent/ui_command", payload)
    if "error" in reply:
        raise RuntimeError(f"ui_command failed: {reply['error']} payload={payload}")
    return reply["result"]


def state(engine: V2Engine) -> dict:
    reply = engine.call("agent/ui_state", {})
    if "error" in reply:
        raise RuntimeError(f"ui_state failed: {reply['error']}")
    return reply["result"]


def raw(engine: V2Engine, name: str, arguments: dict, *, confirm: bool = False) -> dict:
    params: dict = {"name": name, "arguments": arguments, "dry_run": False}
    if confirm:
        params["confirm"] = True
    reply = engine.call("tools/call", params)
    if "error" in reply:
        return {"ok": False, "code": "rpc_error", "message": str(reply["error"])}
    return reply["result"]["structuredContent"]


def child_line(item: dict) -> str:
    roles = ",".join(str(r) for r in (item.get("roles") or [])) or "?"
    return (f"CHILD {item.get('child_id', '?')} role={roles} status={item.get('status', '?')} "
            f"steps={item.get('steps', '?')} tools={item.get('tool_call_count', '?')} "
            f"approved={item.get('writes_approved', 0)} rejected={item.get('writes_rejected', 0)} "
            f"actor={item.get('last_approval_actor', '')}")


def run(engine: V2Engine, brief: str, timeout: float, approve_grace: float) -> dict:
    """Relay one brief and babysit approvals. Returns a run summary dict."""
    started = ui(engine, {"action": "ask", "prompt": brief})
    print(f"ASK_OK={bool(started.get('ok', False))}", flush=True)
    deadline = time.monotonic() + timeout
    seen: dict[str, str] = {}
    pending_since: dict[str, float] = {}
    main_approvals = 0
    fallback_approvals = 0
    last: dict = {}
    stalls = 0
    while time.monotonic() < deadline:
        try:
            snap = state(engine)
        except (TimeoutError, OSError) as exc:
            # The bridge answers one request at a time, and a long tool call
            # (exec.run on a whole build) keeps the editor busy past the socket
            # timeout. Treat that as "still working", not as a probe failure.
            stalls += 1
            if stalls >= 8:
                raise RuntimeError(f"editor stopped answering the bridge: {exc}") from exc
            print(f"SNAPSHOT_RETRY {stalls} {exc}", flush=True)
            time.sleep(1.0)
            continue
        stalls = 0
        last = snap.get("llm", {}) if isinstance(snap, dict) else {}
        if not isinstance(last, dict):
            last = {}
        chat_id = str(snap.get("active_chat_id", ""))
        pending = last.get("pending_approval", {})
        if pending:
            print(f"APPROVE_MAIN {pending.get('tool', '?')}", flush=True)
            try:
                ui(engine, {"action": "approve", "chat_id": chat_id, "remember": False})
            except (TimeoutError, OSError) as exc:
                # The click is queued even when the reply is late; retrying the
                # same approval is harmless (the host ignores an empty tray).
                print(f"APPROVE_MAIN_RETRY {exc}", flush=True)
                time.sleep(1.0)
                continue
            main_approvals += 1
            time.sleep(0.2)
            continue
        children = snap.get("subagents") or []
        for item in children:
            if not isinstance(item, dict):
                continue
            cid = str(item.get("child_id", "?"))
            key = f"{item.get('status')}|{item.get('steps')}"
            if seen.get(cid) != key:
                seen[cid] = key
                print(child_line(item), flush=True)
            if item.get("pending_write"):
                pending_since.setdefault(cid, time.monotonic())
                tool = (item.get("pending_write") or {}).get("tool", "?")
                waited = time.monotonic() - pending_since[cid]
                if approve_grace >= 0 and waited >= approve_grace:
                    # Human fallback: the operator sees a stalled write and signs
                    # it. A lead that approves its own team is recorded separately
                    # through `last_approval_actor` / writes_approved.
                    try:
                        reply = raw(engine, "agent.team", {"action": "approve", "child_id": cid, "approve": True})
                    except (TimeoutError, OSError) as exc:
                        print(f"HUMAN_FALLBACK_RETRY {cid} {exc}", flush=True)
                        time.sleep(1.0)
                        continue
                    print(f"HUMAN_FALLBACK_APPROVE {cid} {tool} ok={reply.get('ok')} "
                          f"code={reply.get('code', '')} waited={waited:.1f}s", flush=True)
                    fallback_approvals += 1
                    pending_since.pop(cid, None)
            else:
                pending_since.pop(cid, None)
        phase = str(last.get("phase", ""))
        if phase in {"done", "failed"} or str(last.get("status", "")) in {"done", "failed", "max_steps"}:
            break
        time.sleep(0.5)
    else:
        last["_timeout"] = True
    last["_approved"] = main_approvals
    last["_fallback"] = fallback_approvals
    last["_children"] = state(engine).get("subagents") or []
    return last


def _endpoint_error(endpoint: str) -> str | None:
    """Return a reason string when the model relay cannot be reached.

    This probe drives a real team against a real model; without a reachable
    relay the run produces an empty project and the verify step fails with no
    useful signal. Report that as an explicit skip instead of a red result.
    """
    parsed = urllib.parse.urlparse(endpoint)
    host = parsed.hostname or "127.0.0.1"
    port = parsed.port or (443 if parsed.scheme == "https" else 80)
    try:
        with socket.create_connection((host, port), timeout=3.0):
            return None
    except OSError as exc:
        return str(exc)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--endpoint", default="http://127.0.0.1:3425/v1/chat/completions")
    parser.add_argument("--key", default="test")
    parser.add_argument("--model", default="auto/deepseek-v4.1-flash")
    parser.add_argument("--brief", choices=sorted(BRIEFS), default="team")
    parser.add_argument("--max-steps", type=int, default=64)
    parser.add_argument("--timeout", type=float, default=2400.0)
    parser.add_argument("--approve-grace", type=float, default=25.0,
                        help="seconds a child write may wait before the human proxy signs it (-1 = never)")
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--chat-name", default="agent-chats-g296.json")
    parser.add_argument("--chat-dir", default="docs/evidence/g296")
    parser.add_argument("--skip-model", action="store_true")
    parser.add_argument("--product", type=Path, default=None)
    args = parser.parse_args()

    if not args.skip_model:
        endpoint_error = _endpoint_error(args.endpoint)
        if endpoint_error is not None:
            print(f"PROBE_SKIP=no model relay at {args.endpoint} ({endpoint_error})")
            return 0

    root = Path(tempfile.mkdtemp(prefix="g296-team-"))
    project = root / "project"
    try:
        source = args.product if args.product is not None else REPO / "tests" / "fixtures" / "g291-breakout-start"
        shutil.copytree(source, project, ignore=shutil.ignore_patterns(".godot", "*.uid", "*.import"))
        policy = project / ".agent" / "team_policy.json"
        policy.parent.mkdir(parents=True, exist_ok=True)
        policy.write_text(json.dumps(TEAM_POLICY, ensure_ascii=False, indent=2), encoding="utf-8")
        with V2Engine(exe=args.exe, project=project, token="g296team", headless=False, timeout=90.0) as engine:
            print(f"EDITOR_LOG={engine.log_path}", flush=True)
            if not args.skip_model:
                configured = ui(engine, {
                    "action": "configure",
                    "options": {
                        "endpoint": args.endpoint,
                        "model": args.model,
                        "api_key": args.key,
                        "api_style": "openai",
                        "vision_mode": "always",
                        "max_steps": args.max_steps,
                        "max_tokens": 16384,
                        "context_tokens": 65536,
                        "max_images_per_step": 2,
                        "max_images_per_turn": 16,
                        "auto_continue": True,
                        "timeout_sec": 300,
                    },
                })
                print(f"CONFIGURE_OK={bool(configured.get('ok', False))}", flush=True)
                final_state = run(engine, BRIEFS[args.brief], args.timeout, args.approve_grace)
                print(f"PHASE={final_state.get('phase', '')} STATUS={final_state.get('status', '')}", flush=True)
                print(f"STEPS={final_state.get('step_count', -1)} TOOL_CALLS={final_state.get('tool_call_count', -1)}", flush=True)
                print(f"MAIN_APPROVALS={final_state.get('_approved', 0)} HUMAN_FALLBACK={final_state.get('_fallback', 0)}", flush=True)
                children = [c for c in (final_state.get("_children") or []) if isinstance(c, dict)]
                print(f"CHILDREN={len(children)}", flush=True)
                for item in children:
                    print(child_line(item), flush=True)
                    tools = [str(t.get("name", "")) for t in (item.get("recent_tools") or []) if isinstance(t, dict)]
                    print(f"CHILD_TOOLS {item.get('child_id', '?')} {','.join(tools)}", flush=True)
                print(f"ASSISTANT_LEN={len(str(final_state.get('assistant_text', '')))}", flush=True)
                print(f"ASSISTANT={str(final_state.get('assistant_text', ''))[:400]}", flush=True)
                print(f"ACCEPTANCE ok={final_state.get('acceptance_ok', '?')} "
                      f"retries={final_state.get('acceptance_retries', '?')} "
                      f"unmet={final_state.get('acceptance_unmet', '?')}", flush=True)
                main_tools = [str(t.get("name", "")) for t in (final_state.get("recent_tool_calls") or [])
                              if isinstance(t, dict)]
                print(f"MAIN_TOOLS {','.join(main_tools)}", flush=True)
                if final_state.get("_timeout"):
                    print("WARN model_run_timeout", flush=True)
                print(f"CONTRACT_EXISTS={(project / '.agent' / 'acceptance.json').exists()}", flush=True)

            ok, _ = verify(engine, project)
            print(f"G296_VERIFY={'PASS' if ok else 'FAIL'}", flush=True)

            store = find_chat_store(str(project))
            if store is not None and not args.skip_model:
                target = REPO / args.chat_dir / args.chat_name
                target.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(store, target)
                saved = json.loads(target.read_text(encoding="utf-8"))
                messages = sum(len(chat.get("messages") or []) for chat in saved.get("chats") or [])
                print(f"CHAT_STORE={store} -> {target} msgs={messages}", flush=True)
            else:
                print("CHAT_STORE=none", flush=True)
            return 0 if ok else 1
    finally:
        print(f"PROJECT={project}", flush=True)
        if not args.keep:
            shutil.rmtree(root, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main())
