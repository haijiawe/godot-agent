#!/usr/bin/env python3
"""G211 acceptance driver: workbench driven by a real plan and team queue.

The driver also runs a local OpenAI-compatible SSE endpoint that answers every
request with one ``workspace_read`` tool call after a short delay. That keeps
one real subagent in ``running`` long enough to capture the member rows, then
lets the probe exercise pause at a real step boundary and resume again.
"""

from __future__ import annotations

import argparse
import json
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

from harness import (
    DEFAULT_EXE,
    ROOT,
    ProjectSandbox,
    require_markers,
    run_editor,
)

FIXTURE = ROOT / "tests" / "fixtures" / "g211-workbench-data"
USER_DIR_NAME = "g211_workbench_data_probe"
REQUIRED = [
    "host_present",
    "engine_mode_set",
    "chat_id_present",
    "auto_resume_off",
    "plan_applied",
    "plan_id",
    "step_read_0",
    "step_read_1",
    "plan_two_of_four",
    "team_enqueued",
    "team_queue_over_eight",
    "workbench_controls_present",
    "workbench_visible",
    "workbench_subtitle_real",
    "workbench_head_badge",
    "workbench_hub_tasks_meta",
    "workbench_hub_team_meta",
    "tasks_page_visible",
    "team_page_visible",
    "task_progress_visible",
    "task_progress_two_of_four",
    "task_title_in_card",
    "task_status_visible",
    "task_steps_toggle",
    "task_done_steps_in_card",
    "task_next_step_in_card",
    "task_steps_expanded",
    "task_steps_collapsed",
    "next_suggestion_real",
    "next_title_real",
    "workbench_more_menu",
    "queue_row_real",
    "queue_row_click",
    "activity_row_real",
    "footer_status_real",
    "next_action_visible",
    "queue_expand_visible",
    "queue_first_item",
    "queue_action_collapsed",
    "queue_action_expanded",
    "queue_expanded_nine",
    "queue_collapsed_again",
    "team_paused_hint",
    "team_roles_real",
    "team_activity_shows_queue",
    "team_actions_wrap_container",
    "team_log_toggle_visible",
    "team_log_collapsed_default",
    "team_log_expands",
    "team_log_collapses",
    "llm_endpoint_present",
    "team_member_row_real",
    "team_member_progress_real",
    "team_member_card_visible",
    "team_member_state_pill",
    "team_member_detail_hit_target",
    "team_activity_visible_with_rows",
    "member_pause_hit_target",
    "head_badge_member",
    "queue_time_refreshes",
    "queue_menu_opens",
    "queue_move_up",
    "queue_move_down",
    "queue_cancel_removed",
    "member_pause_action",
    "member_paused",
    "member_resume_action",
    "member_resumed",
    "member_stop_action",
    "member_cancelled",
    "shot_saved",
]


def _sse(payload: dict | str) -> str:
    body = payload if isinstance(payload, str) else json.dumps(payload, ensure_ascii=False)
    return f"data: {body}\n\n"


class ToolLoopLlm:
    """A deterministic OpenAI-compatible SSE endpoint that keeps calling a read tool.

    Each request waits briefly, then answers with one ``workspace_read`` tool
    call. That gives the probe a real streaming step long enough to press
    pause, and a safe boundary right after the tool round where the pause takes
    effect. Resume starts the next request and the loop continues until the
    probe stops the child.
    """

    def __init__(self) -> None:
        outer = self

        class Handler(BaseHTTPRequestHandler):
            protocol_version = "HTTP/1.1"

            def do_POST(self) -> None:  # noqa: N802
                length = int(self.headers.get("Content-Length", "0"))
                self.rfile.read(length)
                time.sleep(0.25)
                outer.calls += 1
                call_id = f"g211_call_{outer.calls}"
                data = (
                    _sse({"choices": [{"delta": {"role": "assistant"}}]})
                    + _sse({
                        "choices": [
                            {
                                "delta": {
                                    "tool_calls": [
                                        {
                                            "index": 0,
                                            "id": call_id,
                                            "type": "function",
                                            "function": {
                                                "name": "workspace_read",
                                                "arguments": json.dumps({"path": "res://g211_missing.txt"}),
                                            },
                                        }
                                    ]
                                }
                            }
                        ]
                    })
                    + _sse({"choices": [{"delta": {}, "finish_reason": "tool_calls"}]})
                    + _sse({"choices": [], "usage": {"prompt_tokens": 30, "completion_tokens": 5}})
                    + _sse("[DONE]")
                ).encode("utf-8")
                try:
                    self.send_response(200)
                    self.send_header("Content-Type", "text/event-stream")
                    self.send_header("Cache-Control", "no-cache")
                    self.send_header("Content-Length", str(len(data)))
                    self.send_header("Connection", "close")
                    self.end_headers()
                    self.wfile.write(data)
                    self.wfile.flush()
                except OSError:
                    pass

            def log_message(self, _format: str, *_args: object) -> None:
                return

        self.calls = 0
        self._server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self._server.daemon_threads = True

    @property
    def endpoint(self) -> str:
        host, port = self._server.server_address
        return f"http://{host}:{port}/v1/chat/completions"

    def __enter__(self) -> ToolLoopLlm:
        import threading

        self._thread = threading.Thread(target=self._server.serve_forever, daemon=True)
        self._thread.start()
        return self

    def __exit__(self, *_: object) -> None:
        self._server.shutdown()
        self._server.server_close()
        self._thread.join(timeout=2.0)


def run(
    exe: Path,
    keep: bool,
    timeout: float,
    headful: bool,
    shot: Path | None,
    team_shot: Path | None,
    paused_shot: Path | None,
) -> None:
    with (
        ToolLoopLlm() as llm,
        ProjectSandbox(
            FIXTURE,
            prefix="g211-workbench-data-",
            user_dir_name=USER_DIR_NAME,
            keep=keep,
            log_name="g211-workbench.log",
        ) as sandbox,
    ):
        assert sandbox.project is not None
        assert sandbox.log_path is not None
        extra = ["--agent-allow-danger", f"--g211-llm-endpoint={llm.endpoint}"]
        if not headful:
            extra.append("--headless")
        if headful and shot is not None:
            shot.parent.mkdir(parents=True, exist_ok=True)
            extra.append(f"--g211-shot={shot.resolve()}")
        if headful and team_shot is not None:
            team_shot.parent.mkdir(parents=True, exist_ok=True)
            extra.append(f"--g211-team-shot={team_shot.resolve()}")
        if headful and paused_shot is not None:
            paused_shot.parent.mkdir(parents=True, exist_ok=True)
            extra.append(f"--g211-paused-shot={paused_shot.resolve()}")
        result = run_editor(
            exe,
            sandbox.project,
            extra_args=extra,
            timeout=timeout,
            log_path=sandbox.log_path,
        )
        result.require_success()
        required = list(REQUIRED)
        if not (headful and shot is not None):
            required.remove("shot_saved")
        if headful and team_shot is not None:
            required.append("team_shot_saved")
        if headful and paused_shot is not None:
            required.append("paused_shot_saved")
        require_markers(result.output, "G211", required)
        if headful and shot is not None and not shot.exists():
            raise RuntimeError(f"screenshot was not written: {shot}")
        if headful and team_shot is not None and not team_shot.exists():
            raise RuntimeError(f"team screenshot was not written: {team_shot}")
        if headful and paused_shot is not None and not paused_shot.exists():
            raise RuntimeError(f"paused screenshot was not written: {paused_shot}")
        print(f"G211_CHECKS={len(required)}")
        print(f"G211_LOG={sandbox.log_path}")
        if keep:
            print(f"G211_PROJECT={sandbox.project}")
            print(f"G211_USER_DIR={sandbox.user_dir}")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=240.0)
    parser.add_argument("--headful", action="store_true")
    parser.add_argument("--shot", type=Path)
    parser.add_argument("--team-shot", type=Path)
    parser.add_argument("--paused-shot", type=Path)
    args = parser.parse_args()
    run(args.exe, args.keep, args.timeout, args.headful, args.shot, args.team_shot, args.paused_shot)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
