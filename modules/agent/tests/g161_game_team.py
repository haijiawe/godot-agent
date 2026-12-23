#!/usr/bin/env python3
"""G161 acceptance driver: professional game-development team role pack."""

from __future__ import annotations

import argparse
import json
import shutil
import subprocess
import tempfile
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g161-game-team"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")
REQUESTS: list[dict] = []

ROLE_TOOLS = {
    "qa": (
        ["test.run", "playtest.run"],
        ["workspace.apply_patch"],
    ),
    "performance": (
        ["runtime.stats", "playtest.run"],
        ["workspace.apply_patch"],
    ),
    "release": (
        ["export.run", "project.query"],
        ["scene.mutate"],
    ),
    "localization": (
        ["localization.mutate", "resource.mutate"],
        ["scene.mutate"],
    ),
    "designer": (
        ["workspace.batch", "resource.mutate", "resource.save", "playtest.run"],
        ["scene.mutate", "engine.build"],
    ),
    "combat": (
        ["scene.mutate", "physics.mutate", "script.run"],
        ["audio.mutate"],
    ),
    "numeric": (
        ["resource.mutate", "curve.mutate", "script.run"],
        ["scene.mutate"],
    ),
    "level": (
        ["scene.mutate", "tilemap.mutate", "tileset.mutate", "navigation.bake", "physics.mutate", "playtest.run"],
        ["workspace.apply_patch", "script.run"],
    ),
    "narrative": (
        ["localization.mutate", "workspace.batch", "resource.mutate"],
        ["scene.mutate", "image.mutate"],
    ),
    "art": (
        ["image.mutate", "material.mutate", "shader.mutate", "theme.mutate", "mesh.mutate"],
        ["script.run", "scene.mutate"],
    ),
    "concept": (
        ["image.mutate", "resource.mutate"],
        ["scene.mutate"],
    ),
    "model-3d": (
        ["mesh.mutate", "material.mutate"],
        ["scene.mutate"],
    ),
    "environment": (
        ["scene.mutate", "tileset.mutate", "navigation.bake"],
        ["script.run"],
    ),
    "ui": (
        ["theme.mutate", "runtime.ui", "project.setting"],
        ["audio.mutate"],
    ),
    "animation": (
        [
            "animation.mutate",
            "curve.mutate",
            "runtime.animation",
            "scene.mutate",
            "resource.mutate",
            "resource.save",
            "skeleton.mutate",
        ],
        ["audio.mutate"],
    ),
    "vfx": (
        ["particles.mutate", "material.mutate", "shader.mutate", "shader.validate"],
        ["script.run"],
    ),
    "tech-art": (
        ["material.mutate", "shader.mutate", "shader.query", "gi.bake"],
        ["script.run"],
    ),
    "audio": (
        ["audio.mutate", "audio.query", "runtime.audio"],
        ["scene.mutate", "image.mutate"],
    ),
    "program-lead": (
        ["workspace.apply_patch", "script.run", "engine.build", "project.input", "project.setting", "playtest.run"],
        ["scene.mutate", "audio.mutate"],
    ),
    "godot": (
        ["script.run", "engine.build", "scene.mutate", "scene.create", "scene.save", "scene.open"],
        ["audio.mutate"],
    ),
    "engine-dev": (
        ["engine.build", "project.input"],
        ["scene.mutate"],
    ),
    "server": (
        ["script.run", "runtime.input"],
        ["scene.mutate"],
    ),
    "tools": (
        ["workspace.batch", "engine.build", "sandbox.probe"],
        ["scene.mutate", "runtime.run"],
    ),
    "security": (
        ["sandbox.status", "git.diff", "workspace.apply_patch"],
        ["scene.mutate", "export.run"],
    ),
}

ROLE_LABELS = {
    "qa": "测试（QA）",
    "performance": "性能与兼容性测试",
    "release": "构建与发布",
    "localization": "本地化",
    "designer": "主策划",
    "combat": "战斗策划",
    "numeric": "数值策划",
    "level": "关卡策划",
    "narrative": "文案策划",
    "art": "主美术",
    "concept": "原画（概念设计）",
    "model-3d": "3D 角色",
    "environment": "3D 场景与地编",
    "ui": "UI 与 UX 设计",
    "animation": "动画",
    "vfx": "特效（VFX）",
    "tech-art": "技术美术（TA）",
    "audio": "音频设计",
    "program-lead": "主程序",
    "godot": "Godot 游戏开发",
    "engine-dev": "引擎与图形渲染开发",
    "server": "服务端开发",
    "tools": "工具与管线工程师",
    "security": "安全与合规工程师",
}

EXPECTED_ROLES = [
    "orchestrator",
    *ROLE_TOOLS.keys(),
]

ROLE_TAGS = {role: "G161_" + role.upper().replace("-", "_") for role in ROLE_TOOLS}
ROLE_REPORTS = {role: role + "_report" for role in ROLE_TOOLS}
SPAWN_BATCH_COUNT = (len(ROLE_TOOLS) + 3) // 4


def _sse(payload: dict | str) -> str:
    body = payload if isinstance(payload, str) else json.dumps(payload, ensure_ascii=False)
    return f"data: {body}\n\n"


def _final(text: str) -> str:
    return (
        _sse({"choices": [{"delta": {"role": "assistant", "content": text}}]})
        + _sse({"choices": [{"delta": {}, "finish_reason": "stop"}]})
        + _sse({"choices": [], "usage": {"prompt_tokens": 100, "completion_tokens": 20}})
        + _sse("[DONE]")
    )


def _tool_response(call_id: str, name: str, args: dict) -> str:
    call = {
        "choices": [
            {
                "delta": {
                    "tool_calls": [
                        {
                            "index": 0,
                            "id": call_id,
                            "type": "function",
                            "function": {
                                "name": name,
                                "arguments": json.dumps(args, ensure_ascii=False),
                            },
                        }
                    ]
                }
            }
        ]
    }
    return (
        _sse({"choices": [{"delta": {"role": "assistant"}}]})
        + _sse(call)
        + _sse({"choices": [{"delta": {}, "finish_reason": "tool_calls"}]})
        + _sse({"choices": [], "usage": {"prompt_tokens": 100, "completion_tokens": 10}})
        + _sse("[DONE]")
    )


def _last_user(messages: list[dict]) -> str:
    text = ""
    for message in messages:
        if message.get("role") == "user":
            text = str(message.get("content", ""))
    return text


class _Handler(BaseHTTPRequestHandler):
    def do_POST(self) -> None:  # noqa: N802
        length = int(self.headers.get("Content-Length", "0"))
        body = json.loads(self.rfile.read(length) or b"{}")
        REQUESTS.append(body)
        messages = body.get("messages", [])
        has_tool_result = any(message.get("role") == "tool" for message in messages)
        prompt = _last_user(messages)
        text = "team_ok"
        matched_role = ""
        for role, tag in ROLE_TAGS.items():
            if tag in prompt:
                text = ROLE_REPORTS[role]
                matched_role = role
                break
        if matched_role == "designer" and not has_tool_result:
            payload = _tool_response(
                "call_g161_designer_read",
                "workspace_read",
                {"path": "project.godot", "mode": "file"},
            ).encode("utf-8")
        else:
            payload = _final(text).encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Content-Length", str(len(payload)))
        self.end_headers()
        self.wfile.write(payload)

    def log_message(self, *args: object) -> None:
        pass


COMMON = [
    "host_present",
    "policy_loaded",
    "policy_valid",
    "policy_preset",
    "policy_default_producer",
    "policy_role_count",
    "policy_chinese_labels",
    "policy_role_descriptions",
    "session_present",
    "chat_present",
    "set_producer",
    "roster_ok",
    "roster_team_name",
    "roster_lead_role",
    "roster_lead_label",
    "roster_member_count",
    "roster_member_labels",
    "roster_read_only_note",
    "team_tool_roster",
    "team_tool_member_count",
    "team_tool_ok_catalog",
    "team_tool_catalog_count",
    "team_tool_catalog_job_label",
    "team_tool_catalog_compact",
    "producer_has_agent_team",
    "producer_has_playtest",
    "producer_hides_direct_write",
    "team_tool_spawn_preview_count",
    "team_tool_spawn_preview_read_only",
    "mock_endpoint",
    "mock_llm_configured",
    "all_member_reports",
    "child_tool_schemas_scoped",
    "team_report_ok",
    "team_report_member_count",
    "team_report_contains_all",
    "team_tool_report",
    "team_history_recent_tools",
    "workbench_brand_chinese",
    "workbench_tabs_removed",
    "workbench_roster_team",
    "workbench_roster_lead_chinese",
    "workbench_roster_cards",
    "workbench_designer_card",
    "workbench_roster_collapsed",
    "workbench_agents_active",
    "workbench_roster_toggle",
    "chat_team_activity",
    "chat_team_activity_summary",
    "chat_team_activity_open",
    "chat_team_member_detail",
    "chat_team_member_result",
    "chat_team_member_tools",
    "chat_team_member_tool_name",
    "chat_team_member_close",
    "chat_team_member_closed",
    "workbench_role_select_present",
    "workbench_role_count",
    "workbench_role_ids_hidden",
    "workbench_role_labels_chinese",
]


def required() -> list[str]:
    names = list(COMMON)
    names.extend(f"policy_has_{role}" for role in EXPECTED_ROLES)
    names.extend(f"child_role_{role}" for role in ROLE_TOOLS)
    for i in range(1, SPAWN_BATCH_COUNT + 1):
        names.extend([
            f"spawn_batch_{i}_ok",
            f"spawn_batch_{i}_started",
            f"spawn_batch_{i}_reports",
        ])
    for role, (present, absent) in ROLE_TOOLS.items():
        names.append(f"{role}_nonempty")
        names.extend(f"{role}_has_{name}" for name in present)
        names.extend(f"{role}_hides_{name}" for name in absent)
    return names


def run(
    exe: Path,
    keep: bool,
    timeout: float,
    headful: bool = False,
    shot_team: Path | None = None,
    shot_report: Path | None = None,
    shot_chat: Path | None = None,
) -> None:
    tmp = Path(tempfile.mkdtemp(prefix="g161-team-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid", "*.import"))
    server = ThreadingHTTPServer(("127.0.0.1", 0), _Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    REQUESTS.clear()
    endpoint = f"http://127.0.0.1:{server.server_address[1]}/v1/chat/completions"
    try:
        cmd = [
            str(exe),
            "--editor",
            *([] if headful else ["--headless"]),
            "--path",
            str(project),
            "--agent-allow-danger",
            f"--g161-endpoint={endpoint}",
        ]
        if shot_team is not None:
            cmd.append(f"--g161-shot-team={shot_team}")
        if shot_report is not None:
            cmd.append(f"--g161-shot-report={shot_report}")
        if shot_chat is not None:
            cmd.append(f"--g161-shot-chat={shot_chat}")
        log_path = tmp / "g161.log"
        with log_path.open("w", encoding="utf-8", errors="replace") as log_file:
            try:
                completed = subprocess.run(
                    cmd,
                    cwd=project,
                    stdout=log_file,
                    stderr=subprocess.STDOUT,
                    timeout=timeout,
                )
            except subprocess.TimeoutExpired as exc:
                log_file.flush()
                partial = log_path.read_text(encoding="utf-8", errors="replace")
                raise RuntimeError(f"editor timed out after {timeout:.0f}s\n{partial[-20000:]}") from exc
        output = log_path.read_text(encoding="utf-8", errors="replace")
        if completed.returncode != 0:
            highlights = [
                line
                for line in output.splitlines()
                if line.startswith(("G161_FAIL=", "G161_CHECKS=", "G161_MOCK_REQUESTS=", "G161_FAILURES="))
            ]
            raise RuntimeError(f"editor exited {completed.returncode}\n" + "\n".join(highlights[-120:]))
        if "G161_RESULT=PASS" not in output or "G161_FAILURES=0" not in output:
            raise RuntimeError(f"G161 probe did not pass\n{output[-20000:]}")
        names = required()
        missing = [name for name in names if f"G161_PASS={name}" not in output]
        if missing:
            raise RuntimeError(f"missing G161_PASS entries: {missing}\n{output[-20000:]}")
        if len(REQUESTS) < len(ROLE_TOOLS):
            raise RuntimeError(f"mock LLM saw only {len(REQUESTS)} requests\n{output[-20000:]}")
        joined = json.dumps(REQUESTS, ensure_ascii=False)
        if "。。" in joined:
            raise RuntimeError(
                "child prompt contains a doubled full stop; trim the role description before the template period"
            )
        for marker in ("完成标准：", "工作方法：", "报告要求："):
            if marker not in joined:
                raise RuntimeError(f"child prompt is missing {marker}")
        if "每条结论带环境" not in joined:
            raise RuntimeError("QA child prompt is missing its role-specific standard")
        for role, label in ROLE_LABELS.items():
            if role == "orchestrator":
                continue
            if label not in joined:
                raise RuntimeError(f"role label {label!r} missing from subagent prompts")
        if "只读子代理" not in joined:
            raise RuntimeError("read-only subagent prompt is not Chinese")
        for shot in (shot_chat, shot_team, shot_report):
            if shot is not None and not shot.exists():
                raise RuntimeError(f"screenshot was not written: {shot}")
        print(f"G161_MOCK_REQUESTS={len(REQUESTS)}")
        print(f"G161_LOG={log_path}")
        print(f"G161_CHECKS={len(names)}")
        if keep:
            print(f"G161_PROJECT={project}")
        else:
            shutil.rmtree(tmp, ignore_errors=True)
    except Exception:
        print(f"G161_TMP={tmp}")
        raise
    finally:
        server.shutdown()
        server.server_close()
        thread.join(timeout=2)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=240.0)
    parser.add_argument("--headful", action="store_true")
    parser.add_argument("--shot-team", type=Path)
    parser.add_argument("--shot-report", type=Path)
    parser.add_argument("--shot-chat", type=Path)
    args = parser.parse_args()
    run(args.exe, args.keep, args.timeout, args.headful, args.shot_team, args.shot_report, args.shot_chat)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
