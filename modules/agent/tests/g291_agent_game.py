#!/usr/bin/env python3
"""G291 — let the project agent build a playable Breakout from an empty project.

The fixture only has project.godot: no scene, no script, no input map. The model
gets a Chinese product brief and must use the real tool surface to create the
scene, write GDScript, register a `playtest_state` command and prove it plays by
calling `playtest.run` itself. This driver launches a headful editor, relays the
brief, auto-approves write/confirm requests, then verifies the result from the
outside (file existence, scene load, a fresh playtest, PNG capture).
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import socket
import struct
import sys
import tempfile
import time
import urllib.parse
from pathlib import Path

sys.stdout.reconfigure(encoding="utf-8")
sys.stderr.reconfigure(encoding="utf-8")

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "benchmarks"))
from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402

PROMPT = """请在当前空工程里从零做一个可玩的 2D 打砖块（Breakout）小游戏，全部用工具落盘，不要我手写代码。

规格：
1. 画面 960×540，主场景 res://breakout/main.tscn，脚本 res://breakout/ 下（可拆多个）；把 application/run/main_scene 设为该场景。
2. 顶部 HUD 用中文显示「分数 N · 砖块 M」，居中或左上，字号 ≥ 20。
3. 挡板：底部 96×14 的圆角或矩形，y≈500；用内置动作 ui_left / ui_right 左右移动，速度 ≥ 250 px/s，限制在画面内。
4. 球：半径 6，从挡板上方以斜 45° 出发，速度 ≥ 220 px/s；碰到左右墙、顶部、挡板、砖块都反弹，落到 y>540 判负。
5. 砖块：4 行 × 6 列 = 24 块，每块 120×24、间距 8，从 y≈70 开始居中；球碰到哪块哪块消失、分数 +10、球反弹。
6. 状态机：playing / win（砖块清零）/ lose（球落底）；win 或 lose 时画面中央显示「胜利」或「失败」，并停止球运动。
7. 必须注册可脚本化验收命令：游戏根脚本在 _ready 里检查 Engine.has_singleton("AgentHost")，有则 register_command("playtest_state", {}, func() -> Dictionary: return {...}) —— 这个 API 是 3 个参数（名字 / schema / 回调），只传两个会报 `Invalid call ... Expected 3 argument(s)`。返回的 Dictionary：{score:int, bricks_left:int, paddle_x:float, ball_x:float, ball_y:float, state:String}，state 取 playing/win/lose。不要依赖截图判断状态。
8. 必须自己用 playtest.run 验证：起游戏 → 等 ≥ 90 帧 → 读 playtest_state → 按住 ui_right ≥ 40 帧再松开 → 再读 playtest_state → capture 截图。断言挡板 x 增大、球位置变化、砖块数 ≤ 24。失败就改代码重跑，直到你自己的 playtest.run 通过。
9. 完成后用中文总结：文件路径、你怎么验证的、最终 playtest_state 的值。

注意：写文件/存场景的回包如果出现 staged=true、written=false 或 saved=false，说明改动进了会话暂存层，还没落盘。按回包里的 next 字段继续（调用 changes.keep 应用），不要靠点界面按钮完成这一步。

不要用 image.mutate 或 canvas.* 画素材，本关只用 ColorRect / Polygon2D / Label 这类原生节点；不要写 .tscn 之外的二进制文件。坐标单位为像素。"""

# G293 对照组：玩法规格一字不改，只把"禁止素材"换成"要求好看"，
# 用来分清"画不出来"是引擎不能画还是模型不去画。
ART_PROMPT = """请在当前空工程里从零做一个**好看的**可玩 2D 打砖块（Breakout）小游戏，全部用工具落盘，不要我手写代码。

玩法规格（必须精确满足）：
1. 画面 960×540，主场景 res://breakout/main.tscn，脚本 res://breakout/ 下（可拆多个）；把 application/run/main_scene 设为该场景。
2. 顶部 HUD 用中文显示「分数 N · 砖块 M」，居中或左上，字号 ≥ 20。
3. 挡板：底部 96×14，y≈500；用内置动作 ui_left / ui_right 左右移动，速度 ≥ 250 px/s，限制在画面内。
4. 球：半径 6，从挡板上方以斜 45° 出发，速度 ≥ 220 px/s；碰到左右墙、顶部、挡板、砖块都反弹，落到 y>540 判负。
5. 砖块：4 行 × 6 列 = 24 块，每块 120×24、间距 8，从 y≈70 开始居中；球碰到哪块哪块消失、分数 +10、球反弹。
6. 状态机：playing / win（砖块清零）/ lose（球落底）；win 或 lose 时画面中央显示「胜利」或「失败」，并停止球运动。
7. 必须注册可脚本化验收命令：游戏根脚本在 _ready 里检查 Engine.has_singleton("AgentHost")，有则 register_command("playtest_state", {}, func() -> Dictionary: return {...}) —— 这个 API 是 3 个参数（名字 / schema / 回调），只传两个会报 `Invalid call ... Expected 3 argument(s)`。返回 {score:int, bricks_left:int, paddle_x:float, ball_x:float, ball_y:float, state:String}。不要依赖截图判断状态。
8. 必须自己用 playtest.run 验证：起游戏 → 等 ≥ 90 帧 → 读 playtest_state → 按住 ui_right ≥ 40 帧再松开 → 再读 playtest_state → capture 截图。断言挡板 x 增大、球位置变化、砖块数 ≤ 24。失败就改代码重跑。
9. 完成后用中文总结：文件路径、你怎么验证的、最终 playtest_state 的值。

美术要求（这次是重点，用户明确说上一版"纯色方块看不出啥"）：
- 允许并鼓励用 canvas.create / canvas.edit / canvas.export（分层画布，能画圆角矩形、椭圆、多边形、渐变、描边、文字）和 image.mutate 生成 PNG 贴图，放到 res://breakout/art/ 下，用 Sprite2D / NinePatchRect / TextureRect 挂上去；也允许写 .svg 让引擎导入。
- 至少做到：砖块有独立贴图（带高光或描边，四行四种色系）、挡板是圆角胶囊并带一道亮边、球有外发光、背景是深空渐变而不是纯色块。
- HUD 与中央提示改用中文字体（SystemFont 列 Microsoft YaHei / Noto Sans CJK SC / SimHei），带描边或投影，别用默认字体直接画。
- 可选加分：砖块碎裂的小方块粒子、球后拖尾、命中时的短促反馈（缩放/闪白）。
- 不要引外部网络图片；所有素材必须由工具画出来并落盘到 res:// 下。

坐标单位为像素。写文件/存场景的回包如果出现 staged=true、written=false 或 saved=false，按回包里的 next 字段调 changes.keep，不要靠点界面按钮。"""

BRIEFS = {"spec": PROMPT, "art": ART_PROMPT}

# G295: the machine-checkable half of the brief. Before this existed the model
# could register `breakout_state`, self-test with that name, pass its own
# playtest, and still leave every harness assertion red. The contract is written
# into the project so project.acceptance, playtest.run and the LLM turn gate all
# agree on the same names and files.
ACCEPTANCE_CONTRACT = {
    "name": "breakout",
    "files": ["breakout/main.tscn"],
    "main_scene": "res://breakout/main.tscn",
    "commands": ["playtest_state"],
    "source_regex": [
        {"file": "**/*.gd", "pattern": "BRICK[_A-Z]*ROWS\\s*(?::\\s*int\\s*)?(?::=|=)\\s*4\\b",
         "why": "砖块必须 4 行（brief 第 5 条）", "severity": "warn"},
        {"file": "**/*.gd", "pattern": "BRICK[_A-Z]*COLS\\s*(?::\\s*int\\s*)?(?::=|=)\\s*6\\b",
         "why": "砖块必须 6 列（brief 第 5 条）", "severity": "warn"},
    ],
}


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


def raw(engine: V2Engine, name: str, arguments: dict, *, dry_run: bool = False, confirm: bool = False) -> dict:
    params: dict = {"name": name, "arguments": arguments, "dry_run": dry_run}
    if confirm:
        params["confirm"] = True
    reply = engine.call("tools/call", params)
    if "error" in reply:
        return {"ok": False, "code": "rpc_error", "message": str(reply["error"])}
    return reply["result"]["structuredContent"]


def wait_done(engine: V2Engine, timeout: float) -> dict:
    deadline = time.monotonic() + timeout
    last: dict = {}
    approved = 0
    while time.monotonic() < deadline:
        current = state(engine)
        last = current.get("llm", {}) if isinstance(current, dict) else {}
        if not isinstance(last, dict):
            last = {}
        pending = last.get("pending_approval", {})
        if pending:
            tool = str(pending.get("tool", "?"))
            print(f"APPROVE {tool}", flush=True)
            ui(engine, {"action": "approve", "chat_id": last.get("chat_id", ""), "remember": False})
            approved += 1
            time.sleep(0.2)
            continue
        phase = str(last.get("phase", ""))
        if phase in {"done", "failed"} or str(last.get("status", "")) in {"done", "failed", "max_steps"}:
            last["_approved"] = approved
            return last
        time.sleep(0.5)
    last["_approved"] = approved
    last["_timeout"] = True
    return last


def png_header_ok(path: Path) -> tuple[bool, int, int]:
    if not path.is_file() or path.stat().st_size < 200:
        return False, 0, 0
    raw_bytes = path.read_bytes()
    if not raw_bytes.startswith(b"\x89PNG\r\n\x1a\n") or len(raw_bytes) < 24:
        return False, 0, 0
    width, height = struct.unpack(">II", raw_bytes[16:24])
    return True, width, height


def step_values(report: dict) -> list[dict]:
    out = []
    for item in report.get("data", {}).get("steps", []) or []:
        data = item.get("data", {}) if isinstance(item, dict) else {}
        value = data.get("value", {}) if isinstance(data, dict) else {}
        if isinstance(value, dict):
            out.append({"value": value, "ok": item.get("ok", False), "type": item.get("type", "")})
    return out


def wait_import_settle(project: Path, timeout: float = 20.0) -> int:
    """Auditing an existing product: opening it triggers an import scan.

    In-session runs must not wait — the editor has been open the whole time, so a
    missing sidecar there means the model never imported its own assets. A
    post-hoc `--product` audit is different: the engine will import on open, and
    the check should judge what the engine can do with the delivered tree.
    """
    suffixes = {".png", ".svg", ".jpg", ".jpeg", ".webp", ".wav", ".ogg", ".ttf", ".otf"}
    deadline = time.monotonic() + timeout
    pending: list[Path] = []
    while time.monotonic() < deadline:
        assets = [p for p in project.rglob("*")
                  if p.is_file() and p.suffix.lower() in suffixes
                  and ".godot" not in p.parts and "addons" not in p.parts]
        pending = [p for p in assets if not p.with_name(p.name + ".import").exists()]
        if not pending:
            return 0
        time.sleep(0.25)
    return len(pending)


def main_scene_of(project: Path) -> str:
    config = project / "project.godot"
    if config.exists():
        for line in config.read_text(encoding="utf-8", errors="replace").splitlines():
            stripped = line.strip()
            if stripped.startswith("run/main_scene="):
                value = stripped.split("=", 1)[1].strip().strip('"')
                if value:
                    return value
    return "res://breakout/main.tscn"


def verify(engine: V2Engine, project: Path) -> tuple[bool, list[str]]:
    checks: list[tuple[str, bool, object]] = []

    scene_res = main_scene_of(project)
    scene_path = project / scene_res.replace("res://", "").replace("/", os.sep)
    scripts = sorted(p for p in project.rglob("*.gd") if "addons" not in p.parts)
    checks.append(("main_scene_declared", scene_path.exists(), [scene_res, str(scene_path)]))
    checks.append(("gd_scripts_exist", len(scripts) > 0, [p.name for p in scripts[:6]]))

    opened = raw(engine, "scene.open", {"path": scene_res})
    checks.append(("scene_opens", opened.get("ok") is True, opened.get("code", "")))
    if opened.get("ok") is True:
        tree = raw(engine, "scene.query", {"depth": 3})
        checks.append(("scene_root_nodes", tree.get("ok") is True
                       and len(tree.get("data", {}).get("nodes", [])) >= 1,
                       len(tree.get("data", {}).get("nodes", []))))

    steps = [
        {"type": "wait", "mode": "frames", "frames": 100, "timeout_ms": 15000, "label": "settle"},
        {"type": "command", "command": "playtest_state", "label": "initial"},
        {"type": "input", "kind": "action", "action": "ui_right", "pressed": True, "label": "hold-right"},
        {"type": "wait", "mode": "frames", "frames": 50, "timeout_ms": 10000, "label": "move-right"},
        {"type": "input", "kind": "action", "action": "ui_right", "pressed": False, "label": "release-right"},
        {"type": "command", "command": "playtest_state", "label": "after-move"},
        {"type": "wait", "mode": "frames", "frames": 90, "timeout_ms": 15000, "label": "ball-flies"},
        {"type": "command", "command": "playtest_state", "label": "after-flight"},
        {"type": "capture", "save_to": "user://agent/g291-playtest.png", "label": "shot"},
        # G294: the art run passed 12/12 with every sprite missing a texture. A
        # screenshot that is one flat colour is not a game, so sample pixels.
        {"type": "capture", "stats": True, "label": "pixel-stats"},
        {"type": "command", "command": "playtest_state", "label": "final"},
    ]
    report = raw(engine, "playtest.run", {
        "scene": scene_res,
        "timeout_ms": 60000,
        "steps": steps,
    }, confirm=True)
    checks.append(("playtest_ok", report.get("ok") is True, [report.get("code", ""), report.get("message", "")]))
    values = step_values(report)
    commands = [v["value"] for v in values if v["ok"] and v["type"] == "command"]
    checks.append(("playtest_state_registered", len(commands) >= 2, len(commands)))

    if len(commands) >= 3:
        initial, moved, flight = commands[0], commands[1], commands[2]
        checks.append(("paddle_moves_right", float(moved.get("paddle_x", -1)) - float(initial.get("paddle_x", -2)) >= 10,
                       [initial.get("paddle_x"), moved.get("paddle_x")]))
        checks.append(("ball_moves", abs(float(flight.get("ball_x", 0)) - float(initial.get("ball_x", 0)) ) >= 4
                       or abs(float(flight.get("ball_y", 0)) - float(initial.get("ball_y", 0))) >= 4,
                       [initial.get("ball_x"), initial.get("ball_y"), flight.get("ball_x"), flight.get("ball_y")]))
        checks.append(("bricks_in_range", 0 <= int(flight.get("bricks_left", -1)) <= 24,
                       flight.get("bricks_left")))
        checks.append(("score_matches_bricks", int(flight.get("score", -1)) == (24 - int(flight.get("bricks_left", 99))) * 10,
                       [flight.get("score"), flight.get("bricks_left")]))
        checks.append(("state_playing", str(flight.get("state", "")) in {"playing", "win", "lose"},
                       flight.get("state")))

    shot_path = ""
    for item in report.get("data", {}).get("steps", []) or []:
        data = item.get("data", {}) if isinstance(item, dict) else {}
        if isinstance(data, dict) and str(data.get("absolute_path", "")).lower().endswith(".png"):
            shot_path = str(data["absolute_path"])
    shot = Path(shot_path) if shot_path else Path()
    ok, width, height = png_header_ok(shot)
    checks.append(("capture_written", ok, [width, height, shot.stat().st_size if shot.exists() else 0]))

    # G294: an unimported asset renders nothing, and every gameplay check above
    # still passes because they only read playtest_state. These two checks look
    # at what the player would actually see.
    asset_suffixes = {".png", ".svg", ".jpg", ".jpeg", ".webp", ".wav", ".ogg", ".ttf", ".otf"}
    assets = [p for p in project.rglob("*")
              if p.is_file() and p.suffix.lower() in asset_suffixes
              and ".godot" not in p.parts and "addons" not in p.parts]
    unimported = [str(p.relative_to(project)) for p in assets
                  if not p.with_name(p.name + ".import").exists()]
    checks.append(("assets_imported", not unimported,
                   {"assets": len(assets), "unimported": unimported[:8]}))

    pixel_stats: dict = {}
    for item in report.get("data", {}).get("steps", []) or []:
        if isinstance(item, dict) and item.get("label") == "pixel-stats":
            pixel_stats = ((item.get("data") or {}).get("stats") or {})
    print(f"PIXEL_STATS={pixel_stats}", flush=True)
    # Rendering real art yields thousands of shades; a uniform/blank frame has a
    # handful. Pick the bar by whether the project ships images at all.
    min_colors = 64 if assets else 3
    checks.append(("capture_not_blank",
                   pixel_stats.get("likely_blank") is False
                   and int(pixel_stats.get("unique_colors", 0)) >= min_colors,
                   dict(pixel_stats, min_colors=min_colors)))

    lines = []
    passed = 0
    for name, condition, detail in checks:
        if condition:
            passed += 1
            lines.append(f"PASS {name}")
        else:
            lines.append(f"FAIL {name} {detail}")
    print("\n".join(lines), flush=True)
    print(f"VERIFY passed={passed} total={len(checks)}", flush=True)
    return passed == len(checks), lines


def find_chat_store(project_root: str) -> Path | None:
    """Newest ChatStore for this project that actually holds messages.

    G294: the empty store of a freshly opened project has the same
    `project_root`, and picking purely by mtime once copied a 604-byte empty
    chat over a 192-message run. Prefer a store with messages; fall back to the
    newest one only when every candidate is empty.
    """
    base = Path(os.environ.get("APPDATA", "")) / "Godot" / "app_userdata"
    if not base.exists():
        return None
    candidates: list[tuple[float, int, Path]] = []
    for path in base.glob("*/agent_chats_*.json"):
        try:
            data = json.loads(path.read_text(encoding="utf-8"))
        except (OSError, json.JSONDecodeError):
            continue
        stored = str(data.get("project_root", ""))
        if Path(stored).resolve() != Path(project_root).resolve():
            continue
        messages = sum(len(chat.get("messages") or []) for chat in data.get("chats") or [])
        candidates.append((path.stat().st_mtime, messages, path))
    if not candidates:
        return None
    with_messages = [item for item in candidates if item[1] > 0]
    return max(with_messages or candidates, key=lambda item: item[0])[2]


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--endpoint", default="http://127.0.0.1:3425/v1/chat/completions")
    parser.add_argument("--key", default=os.environ.get("REAL_MODEL_API_KEY", "test"))
    parser.add_argument("--model", default="trae-cn/deepseek-v4.1-flash-max")
    parser.add_argument("--max-steps", type=int, default=56)
    parser.add_argument("--timeout", type=float, default=900.0)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--chat-name", default="agent-chats-g291.json",
                        help="file name for the saved ChatStore under --chat-dir")
    parser.add_argument("--chat-dir", default="docs/evidence/g291",
                        help="evidence directory for the saved ChatStore")
    parser.add_argument("--skip-model", action="store_true", help="only verify an existing product tree")
    parser.add_argument("--product", type=Path, default=None, help="existing project to verify")
    parser.add_argument("--project-dir", type=Path, default=None,
                        help="copy the fixture into this directory instead of a temp dir, so the result stays somewhere the user can open")
    parser.add_argument("--brief", choices=sorted(BRIEFS), default="spec",
                        help="spec = original brief (native nodes only); art = same gameplay, art allowed")
    parser.add_argument("--contract", choices=("on", "off"), default="on",
                        help="write res://.agent/acceptance.json before the model runs (G295)")
    args = parser.parse_args()

    # Without a reachable relay the model never answers, the project stays empty
    # and the verifier fails on missing files: say so as a skip (same contract as
    # g296) instead of burning the whole timeout.
    if not args.skip_model:
        parsed = urllib.parse.urlparse(args.endpoint)
        host = parsed.hostname or "127.0.0.1"
        port = parsed.port or (443 if parsed.scheme == "https" else 80)
        try:
            with socket.create_connection((host, port), timeout=3.0):
                pass
        except OSError as exc:
            print(f"PROBE_SKIP=no model relay at {args.endpoint} ({exc})")
            return 0

    root = None
    if args.project_dir is not None:
        project = args.project_dir
        if project.exists() and any(project.iterdir()):
            print(f"ERROR project-dir is not empty, refusing to overwrite: {project}", flush=True)
            return 2
        project.mkdir(parents=True, exist_ok=True)
    else:
        root = Path(tempfile.mkdtemp(prefix="g291-breakout-"))
        project = root / "project"
    try:
        source = args.product if args.product is not None else REPO / "tests" / "fixtures" / "g291-breakout-start"
        shutil.copytree(source, project, dirs_exist_ok=True,
                        ignore=shutil.ignore_patterns(".godot", "*.uid", "*.import"))
        if args.contract == "on" and not args.skip_model:
            contract_path = project / ".agent" / "acceptance.json"
            contract_path.parent.mkdir(parents=True, exist_ok=True)
            contract_path.write_text(json.dumps(ACCEPTANCE_CONTRACT, ensure_ascii=False, indent=2),
                                     encoding="utf-8")
        print(f"CONTRACT={args.contract}", flush=True)
        with V2Engine(exe=args.exe, project=project, token="g291breakout", headless=False, timeout=90.0) as engine:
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
                        # llm_protocol.h defaults to 120 s for the whole request;
                        # the gateway model sometimes needs longer than that for
                        # a 40-step build, and the timeout kills it with a 499.
                        "timeout_sec": 300,
                    },
                })
                print(f"CONFIGURE_OK={bool(configured.get('ok', False))}", flush=True)
                started = ui(engine, {"action": "ask", "prompt": BRIEFS[args.brief]})
                print(f"ASK_OK={bool(started.get('ok', False))}", flush=True)
                final_state = wait_done(engine, args.timeout)
                print(f"PHASE={final_state.get('phase', '')} STATUS={final_state.get('status', '')}", flush=True)
                print(f"STEPS={final_state.get('step_count', -1)} TOOL_CALLS={final_state.get('tool_call_count', -1)}", flush=True)
                print(f"IMAGES_SENT={final_state.get('images_sent', -1)} APPROVALS={final_state.get('_approved', 0)}", flush=True)
                # G293: the step budget is also a reply budget.
                print(f"STEPS_LEFT={final_state.get('steps_left', -1)} WIND_DOWN={final_state.get('wind_down_steps', -1)} "
                      f"SUMMARY_TURN={final_state.get('summary_turn', '?')} DROPPED={final_state.get('dropped_summary_tool_calls', -1)}",
                      flush=True)
                print(f"TRUNCATIONS={final_state.get('truncation_streak', -1)} "
                      f"MAX_TRUNCATION_RETRIES={final_state.get('max_truncation_retries', -1)}", flush=True)
                print(f"ACCEPTANCE ok={final_state.get('acceptance_ok', '?')} "
                      f"retries={final_state.get('acceptance_retries', '?')} "
                      f"unmet={final_state.get('acceptance_unmet', '?')}", flush=True)
                print(f"ASSISTANT_LEN={len(str(final_state.get('assistant_text', '')))}", flush=True)
                print(f"ASSISTANT={str(final_state.get('assistant_text', ''))[:400]}", flush=True)
                print(f"STOP_SUMMARY={str(final_state.get('stop_summary', ''))[:200]}", flush=True)
                for call in (final_state.get("recent_tool_calls", []) or [])[-40:]:
                    if isinstance(call, dict):
                        print(f"CALL {call.get('name', '?')} ok={call.get('ok', '?')} {str(call.get('code', ''))}", flush=True)
                if final_state.get("_timeout"):
                    print("WARN model_run_timeout", flush=True)

            if args.product is not None:
                left = wait_import_settle(project)
                print(f"IMPORT_SETTLE_PENDING={left}", flush=True)
            ok, _ = verify(engine, project)
            print(f"G291_VERIFY={'PASS' if ok else 'FAIL'}", flush=True)

            store = find_chat_store(str(project))
            if store is not None and not args.skip_model:
                target = REPO / args.chat_dir / args.chat_name
                target.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(store, target)
                saved = json.loads(target.read_text(encoding="utf-8"))
                saved_messages = sum(len(chat.get("messages") or []) for chat in saved.get("chats") or [])
                print(f"CHAT_STORE={store} -> {target} msgs={saved_messages}", flush=True)
            else:
                print("CHAT_STORE=none", flush=True)

            return 0 if ok else 1
    finally:
        print(f"PROJECT={project}", flush=True)
        if root is not None and not args.keep:
            shutil.rmtree(root, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main())
