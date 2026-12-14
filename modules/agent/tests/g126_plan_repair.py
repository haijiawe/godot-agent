#!/usr/bin/env python3
"""G126 acceptance: plan repair loop and repair-budget stop.

Uses the real engine LLM loop with a deterministic SSE server.

Scenario A (repair): the model first sends an invalid patch, gets a repair
nudge, then sends a valid patch, verifies, and answers. Asserts the repair
round, the retried step evidence, and the written file.

Scenario B (budget): the model keeps calling task.verify without satisfying the
acceptance criterion. With max_repair_rounds=2 the loop must stop after the
third failed verify with status repair_budget_exhausted, not loop forever.
"""

from __future__ import annotations

import argparse
import json
import shutil
import subprocess
import sys
import tempfile
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g126-project"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")

# The mock model has to drive a multi-step plan; PlanRunner rewinds failed
# attempts out of the transcript, so the transcript alone cannot tell a fresh
# conversation from a repaired one. This per-run flag set is cleared in
# _run_mode() before every editor launch.
MOCK_STATE: dict = {}

VALID_PATCH = (
    "--- /dev/null\n"
    "+++ b/g126-repair.txt\n"
    "@@ -0,0 +1,2 @@\n"
    "+hello\n"
    "+world\n"
)

REVIEW_DIFF_PATCH = (
    "--- a/main.gd\n"
    "+++ b/main.gd\n"
    "@@ -1,3 +1,4 @@\n"
    " @tool\n"
    " extends Node\n"
    " \n"
    "+# G200 review diff line\n"
)

CREATE_PATCH = (
    "--- /dev/null\n"
    "+++ b/g207_created.txt\n"
    "@@ -0,0 +1,2 @@\n"
    "+G207 created line\n"
    "+G207 second line\n"
)

SKIP_PATCH = (
    "--- /dev/null\n"
    "+++ b/g207_skip.txt\n"
    "@@ -0,0 +1,1 @@\n"
    "+G207 skip line\n"
)

REPAIR_MARKERS = (
    "plan_enabled",
    "repair_final_text",
    "repair_plan_done",
    "repair_round",
    "repair_nudges",
    "repair_verify_prompt",
    "repair_task_done",
    "repair_step_attempts",
    "repair_first_error",
    "repair_step_done",
    "repair_file_exists",
    "repair_file_content",
)

BATCH_MARKERS = (
    "batch_configured",
    "batch_move_source_created",
    "batch_delete_source_created",
    "batch_ask_started",
    "batch_llm_done",
    "batch_staged_disk_absent",
    "batch_review_entry",
    "batch_review_action",
    "batch_review_diff",
    "batch_review_staged",
    "batch_direct_entry",
    "batch_direct_not_staged",
    "batch_project_review_staged",
    "batch_project_disk_absent",
    "batch_project_applied",
    "batch_copy_disk_absent",
    "batch_move_target_absent",
    "batch_move_source_kept",
    "batch_delete_disk_kept",
    "batch_binary_direct_exists",
    "batch_apply_ok",
    "batch_apply_file_exists",
    "batch_apply_content",
    "batch_copy_applied",
    "batch_move_source_removed",
    "batch_move_target_written",
    "batch_delete_applied",
    "staged_project_result",
    "staged_project_not_created",
    "staged_project_disk_absent",
    "staged_project_scene_disk_absent",
    "staged_resource_handle",
    "staged_resource_result",
    "staged_resource_not_applied",
    "staged_resource_disk_absent",
    "staged_apply_ok",
    "staged_project_applied",
    "staged_project_scene_applied",
    "staged_resource_applied",
    "scene_stage_root_open",
    "scene_stage_current_path",
    "scene_stage_disk_before",
    "scene_stage_mutate",
    "scene_stage_configured",
    "scene_stage_ask",
    "scene_stage_llm_done",
    "scene_stage_disk_absent",
    "scene_stage_review_entry",
    "scene_stage_review_staged",
    "scene_stage_review_diff",
    "scene_stage_review_marker",
    "scene_stage_apply_ok",
    "scene_stage_applied",
    "scene_stage_editor_clean",
)

BUDGET_MARKERS = (
    "plan_enabled",
    "budget_status",
    "budget_stop_reason",
    "budget_repair_round",
    "budget_verify_prompt",
    "budget_nudges",
    "budget_tool_calls",
    "budget_task_state",
    "budget_acceptance",
    "budget_not_done",
    "budget_error_card",
    "budget_error_card_text",
    "budget_status_label",
)

IMAGE_MARKERS = (
    "image_configured",
    "image_done",
    "image_card",
    "image_card_path",
    "image_preview",
    "image_preview_texture",
    "image_preview_size",
    "image_details",
)

VISUAL_MARKERS = (
    "visual_configured",
    "visual_asked",
    "visual_done",
    "visual_mutate_card",
    "visual_image_card",
    "visual_stage",
    "visual_stage_parent",
    "visual_stage_tool",
    "visual_stage_detail",
    "visual_stage_effect",
    "visual_stage_preview",
    "visual_stage_preview_texture",
    "visual_stage_timeline",
    "visual_stage_details",
    "visual_stage_collapsed",
    "visual_stage_expanded",
    "visual_stage_theater",
    "visual_stage_history",
    "visual_stage_shot",
)

HEADFUL_VISUAL_MARKERS = (
    "visual_stage_history_data",
    "visual_stage_history_baseline",
    "visual_stage_history_chain",
    "visual_stage_export_history_path",
    "visual_stage_history_select",
    "visual_stage_history_theater_options",
    "visual_stage_history_theater",
    "visual_stage_theater_columns",
    "visual_stage_theater_center",
    "visual_stage_theater_live",
    "visual_stage_theater_live_pause",
    "visual_stage_theater_live_resume",
    "visual_stage_theater_compare_before",
    "visual_stage_theater_compare_after",
    "visual_stage_theater_overlay",
    "visual_stage_theater_overlay_box",
    "visual_stage_theater_focus",
    "visual_stage_theater_focus_selection",
    "visual_stage_theater_focus_view",
    "visual_stage_theater_focus_view_selection",
    "visual_stage_theater_overlay_click",
    "visual_stage_theater_real_click",
    "visual_2d_chat",
    "visual_2d_configured",
    "visual_2d_asked",
    "visual_2d_done",
    "visual_2d_stage",
    "visual_2d_theater",
    "visual_2d_overlay",
    "visual_2d_overlay_box",
    "visual_2d_theater_focus",
    "visual_2d_theater_focus_selection",
    "visual_2d_theater_focus_view",
    "visual_2d_theater_focus_view_selection",
    "visual_2d_theater_overlay_click",
    "visual_2d_theater_real_click",
    "visual_2d_shot",
)

REVIEW_DIFF_MARKERS = (
    "configured",
    "asked",
    "done",
    "review_staged_disk_unchanged",
    "review_staged_disk_has_no_patch",
    "review_read_sees_staged",
    "review_bytes_sees_staged",
    "review_search_sees_staged",
    "review_diagnostics_sees_staged",
    "review_symbols_sees_staged",
    "review_tree_sees_staged",
    "review_symbols_new_staged",
    "review_symbols_new_disk_absent",
    "review_symbols_new_scan",
    "review_tree_sees_new_staged",
    "review_batch_staged",
    "review_batch_disk_absent",
    "review_batch_reads_staged",
    "review_batch_staged_conflict",
    "resource_write_entry",
    "diff_available",
    "diff_supported",
    "review_staged_flag",
    "review_ui_staged_meta",
    "diff_added",
    "diff_removed",
    "diff_line",
    "ui_nodes",
    "ui_file_present",
    "ui_diff_text",
    "ui_selected_counts",
    "changes_bar_visible",
    "changes_bar_label",
    "changes_bar_detail",
    "changes_bar_keep_present",
    "changes_bar_keep_hides",
    "review_ask_label",
    "review_ask_prefills_prompt",
    "review_apply_label",
    "review_apply_clears_files",
    "review_apply_resource_flag",
    "review_apply_hides_bar",
)

TOOL_GROUP_MARKERS = (
    "configured",
    "asked",
    "done",
    "api_tool_cards",
    "api_group_ids",
    "api_call_ids",
    "ui_group_present",
    "ui_group_title",
    "ui_group_summary",
    "ui_group_rows",
    "ui_group_paths",
    "ui_toggle_present",
    "ui_starts_collapsed",
    "ui_expanded_details",
    "ui_row_details",
    "ui_row_dialog",
)

TOOL_RETRY_MARKERS = (    "configured",
    "button_asked",
    "button_failed_done",
    "button_card_failed",
    "button_card_retryable",
    "button_present",
    "button_retry_done",
    "button_tool_count",
    "button_retry_text",
    "button_card_ok",
    "button_single_result",
    "ui_asked",
    "ui_failed_done",
    "ui_card_retryable",
    "ui_command_ok",
    "ui_retry_done",
    "ui_tool_count",
    "ui_retry_text",
    "ui_card_ok",
    "edit_asked",
    "edit_failed_done",
    "edit_card_retryable",
    "edit_card_args",
    "edit_details_present",
    "edit_button_present",
    "edit_dialog_controls",
    "edit_prefilled",
    "edit_invalid_json",
    "edit_invalid_kept",
    "edit_retry_done",
    "edit_tool_count",
    "edit_retry_text",
    "edit_card_ok",
    "edit_card_args_updated",
    "edit_history_args",
    "edit_single_result",
    "edit_ui_asked",
    "edit_ui_failed_done",
    "edit_ui_card_retryable",
    "edit_ui_command_ok",
    "edit_ui_args_edited",
    "edit_ui_retry_done",
    "edit_ui_tool_count",
    "edit_ui_retry_text",
    "edit_ui_card_ok",
    "edit_ui_card_args",
    "missing_not_found",
    "missing_code",
    "bg_new_chat",
    "bg_asked",
    "bg_failed_done",
    "bg_card_retryable",
    "bg_active_chat",
    "bg_command_ok",
    "bg_command_chat",
    "bg_active_unchanged",
    "bg_retry_done",
    "bg_tool_count",
    "bg_retry_text",
    "bg_active_history_clean",
    "bg_unknown_chat",
    "bg_unknown_code",
)

PREVIEW_MARKERS = (
    "preview_configured",
    "preview_asked",
    "preview_done",
    "preview_card",
    "preview_card_path",
    "preview_button",
    "preview_texture",
    "preview_resized_size",
    "preview_max_dimension",
    "preview_cache_entries",
    "preview_cache_miss",
    "preview_cache_resized",
    "preview_last_size",
    "preview_cache_hit",
    "preview_cache_stable",
)

RESOURCE_MARKERS = (
    "configured",
    "asked",
    "done",
    "resource_count",
    "scene_kind",
    "script_kind",
    "image_kind",
    "resource_paths",
    "resource_result_path",
    "resource_large_fixture",
    "resource_result_tool",
    "resource_result_kind",
    "resource_dedupe",
    "resource_result_touch",
    "state_resources",
    "ui_state_resources",
    "resource_controls",
    "resource_list_count",
    "resource_status",
    "resource_open",
    "new_chat",
    "new_chat_empty",
    "new_chat_list_empty",
    "select_back",
    "restored_resources",
    "restored_list",
)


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
        + _sse({"choices": [], "usage": {"prompt_tokens": 200, "completion_tokens": 20}})
        + _sse("[DONE]")
    )


def _tool_calls(calls: list[tuple[str, str, dict]]) -> str:
    """Emit several tool calls in one assistant turn (the UI groups them)."""
    payload = []
    for index, (call_id, name, args) in enumerate(calls):
        payload.append(
            {
                "index": index,
                "id": call_id,
                "type": "function",
                "function": {"name": name, "arguments": json.dumps(args)},
            }
        )
    return (
        _sse({"choices": [{"delta": {"role": "assistant"}}]})
        + _sse({"choices": [{"delta": {"tool_calls": payload}}]})
        + _sse({"choices": [{"delta": {}, "finish_reason": "tool_calls"}]})
        + _sse({"choices": [], "usage": {"prompt_tokens": 200, "completion_tokens": 20}})
        + _sse("[DONE]")
    )


def _final(text: str) -> str:
    return (
        _sse({"choices": [{"delta": {"role": "assistant", "content": text}}]})
        + _sse({"choices": [{"delta": {}, "finish_reason": "stop"}]})
        + _sse({"choices": [], "usage": {"prompt_tokens": 200, "completion_tokens": 20}})
        + _sse("[DONE]")
    )


def _plan_repair() -> str:
    return _tool_call(
        "call_plan",
        "task_plan",
        {
            "title": "G126 repair",
            "steps": [
                {
                    "id": "s1",
                    "intent": "create the repair target file",
                    "tool": "workspace.apply_patch",
                    "match": {},
                }
            ],
            "acceptance": [],
        },
    )


def _plan_budget() -> str:
    return _tool_call(
        "call_plan",
        "task_plan",
        {
            "title": "G126 budget",
            "steps": [
                {
                    "id": "s1",
                    "intent": "read project.godot",
                    "tool": "workspace.read",
                    "match": {"path": "project.godot"},
                }
            ],
            "acceptance": ["project.godot was read"],
        },
    )


def _verify_empty() -> str:
    return _tool_call("call_verify", "task_verify", {"results": []})


def decide(body: dict) -> str:
    messages = body.get("messages", [])
    tool_count = sum(1 for message in messages if message.get("role") == "tool")
    user_text = "\n".join(
        str(message.get("content", "")) for message in messages if message.get("role") == "user"
    )
    if "g201-tool-group" in user_text:
        print(f"G126_MOCK mode=tool_group tool_count={tool_count}", flush=True)
        if tool_count == 0:
            return _tool_call("call_group_script", "workspace_read", {"path": "res://main.gd"})
        if tool_count == 1:
            return _tool_call("call_group_scene", "workspace_read", {"path": "res://main.tscn"})
        if tool_count == 2:
            return _tool_call("call_group_project", "workspace_read", {"path": "res://project.godot"})
        return _final("G201_TOOL_GROUP_OK")

    if "g207-skip-changed" in user_text:
        print(f"G126_MOCK mode=skip_changed tool_count={tool_count}", flush=True)
        has_skip = any(
            message.get("role") == "tool" and "g207_skip" in str(message.get("content", ""))
            for message in messages
        )
        if not has_skip:
            return _tool_call(
                "call_skip_file",
                "workspace_apply_patch",
                {"patch": SKIP_PATCH, "dry_run": False},
            )
        return _final("G207_SKIP_CHANGED_OK")

    if "g207-create-delete" in user_text:
        print(f"G126_MOCK mode=create_delete tool_count={tool_count}", flush=True)
        has_created = any(
            message.get("role") == "tool" and "g207_created" in str(message.get("content", ""))
            for message in messages
        )
        if not has_created:
            return _tool_call(
                "call_create_file",
                "workspace_apply_patch",
                {"patch": CREATE_PATCH, "dry_run": False},
            )
        return _final("G207_CREATE_DELETE_OK")

    if "g200-review-diff" in user_text:
        print(f"G126_MOCK mode=review_diff tool_count={tool_count}", flush=True)
        if tool_count == 0:
            return _tool_call(
                "call_review_patch",
                "workspace_apply_patch",
                {"patch": REVIEW_DIFF_PATCH, "dry_run": False},
            )
        if tool_count == 1:
            return _tool_call("call_review_read", "workspace_read", {"path": "res://main.gd"})
        return _final("G200_REVIEW_DIFF_OK")

    if "g133-resources" in user_text:
        print(f"G126_MOCK mode=resources tool_count={tool_count}", flush=True)
        if tool_count == 0:
            return _tool_call("call_res_script", "workspace_read", {"path": "res://main.gd"})
        if tool_count == 1:
            return _tool_call("call_res_scene", "workspace_read", {"path": "res://main.tscn"})
        if tool_count == 2:
            return _tool_call(
                "call_res_image",
                "workspace_read",
                {"path": "res://g130_shot.png", "mode": "bytes"},
            )
        if tool_count == 3:
            return _tool_call(
                "call_res_plugin",
                "workspace_read",
                {"path": "res://addons/g126_probe/plugin.gd"},
            )
        if tool_count == 4:
            return _tool_call(
                "call_res_tree",
                "workspace_read",
                {"path": "res://", "mode": "tree", "depth": 0, "max_entries": 64},
            )
        return _final("G133_RESOURCES_OK")

    if "g132-tool-retry-edit-ui" in user_text:
        last_tool_ok = False
        has_result = False
        for message in reversed(messages):
            if message.get("role") != "tool":
                continue
            has_result = True
            try:
                parsed = json.loads(str(message.get("content", "")))
                last_tool_ok = bool(parsed.get("ok", False))
            except (json.JSONDecodeError, AttributeError):
                last_tool_ok = False
            break
        print(
            f"G126_MOCK mode=tool_retry_edit_ui call=call_retry_edit_ui has_result={has_result} ok={last_tool_ok}",
            flush=True,
        )
        if not has_result:
            return _tool_call("call_retry_edit_ui", "workspace_read", {"path": "res://g132-edit-ui-missing.txt"})
        return _final("G132_EDIT_UI_OK" if last_tool_ok else "G132_EDIT_UI_FAILED")

    if "g132-tool-retry-edit" in user_text:
        last_tool_ok = False
        has_result = False
        for message in reversed(messages):
            if message.get("role") != "tool":
                continue
            has_result = True
            try:
                parsed = json.loads(str(message.get("content", "")))
                last_tool_ok = bool(parsed.get("ok", False))
            except (json.JSONDecodeError, AttributeError):
                last_tool_ok = False
            break
        print(
            f"G126_MOCK mode=tool_retry_edit call=call_retry_edit has_result={has_result} ok={last_tool_ok}",
            flush=True,
        )
        if not has_result:
            return _tool_call("call_retry_edit", "workspace_read", {"path": "res://g132-edit-missing.txt"})
        return _final("G132_EDIT_OK" if last_tool_ok else "G132_EDIT_FAILED")

    if "g132-tool-retry" in user_text:
        if "g132-tool-retry-bg" in user_text:
            call_id = "call_retry_bg"
            path = "res://g132-bg.txt"
        else:
            call_id = "call_retry_ui" if "g132-tool-retry-ui" in user_text else "call_retry_button"
            path = "res://g132-ui.txt" if call_id == "call_retry_ui" else "res://g132-button.txt"
        last_tool_ok = False
        has_result = False
        for message in reversed(messages):
            if message.get("role") != "tool":
                continue
            has_result = True
            try:
                parsed = json.loads(str(message.get("content", "")))
                last_tool_ok = bool(parsed.get("ok", False))
            except (json.JSONDecodeError, AttributeError):
                last_tool_ok = False
            break
        print(
            f"G126_MOCK mode=tool_retry call={call_id} has_result={has_result} ok={last_tool_ok}",
            flush=True,
        )
        if not has_result:
            return _tool_call(call_id, "workspace_read", {"path": path})
        return _final("G132_RETRY_OK" if last_tool_ok else "G132_FAILED_AS_EXPECTED")

    if "g140-preview-cache" in user_text:
        print(f"G126_MOCK mode=preview_cache tool_count={tool_count}", flush=True)
        if tool_count == 0:
            return _tool_call(
                "call_preview_large",
                "workspace_read",
                {"path": "res://g140_large.png", "mode": "bytes"},
            )
        return _final("G140_PREVIEW_OK")

    if "g130-image" in user_text:
        print(f"G126_MOCK mode=image tool_count={tool_count}", flush=True)
        if tool_count == 0:
            return _tool_call(
                "call_image",
                "workspace_read",
                {"path": "res://g130_shot.png", "mode": "bytes"},
            )
        return _final("G130_IMAGE_OK")

    if "g274-visual-2d" in user_text:
        print(f"G126_MOCK mode=visual2d tool_count={tool_count}", flush=True)
        if tool_count == 0:
            return _tool_call("call_visual2d_open", "scene_open", {"path": "res://main_2d.tscn"})
        if tool_count == 1:
            return _tool_call(
                "call_visual2d_mutate",
                "scene_mutate",
                {
                    "operations": [
                        {
                            "op": "create",
                            "parent": "/root/Main2D",
                            "type": "ColorRect",
                            "name": "AgentStage2D",
                            "properties": {
                                "position": [300.0, 170.0],
                                "size": [360.0, 200.0],
                                "rotation": 0.42,
                                "pivot_offset": [180.0, 100.0],
                                "color": [0.15, 0.55, 0.95, 1.0],
                            },
                        },
                        {
                            "op": "set",
                            "node": "/root/Main2D/AgentPolygon",
                            "properties": {
                                "position": [660.0, 330.0],
                            },
                        },
                    ],
                },
            )
        if tool_count == 2:
            return _tool_call(
                "call_visual2d_read",
                "workspace_read",
                {"path": "res://g130_shot.png", "mode": "bytes"},
            )
        return _final("G274_VISUAL_2D_OK")

    if "g273-inline" in user_text:
        print(f"G126_MOCK mode=visual-inline tool_count={tool_count}", flush=True)
        if tool_count == 0:
            return _tool_call("call_inline_open", "scene_open", {"path": "res://main.tscn"})
        if tool_count == 1:
            return _tool_call(
                "call_inline_mutate",
                "scene_mutate",
                {
                    "operations": [
                        {
                            "op": "create",
                            "parent": "/root/Main",
                            "type": "CSGBox3D",
                            "name": "AgentInlineCrate",
                            "properties": {
                                "position": [0.0, 0.5, 0.0],
                                "size": [1.0, 1.0, 1.0],
                            },
                        }
                    ],
                },
            )
        if tool_count == 2:
            return _tool_call(
                "call_inline_shot",
                "editor_view",
                {
                    "action": "screenshot",
                    "space": "3d",
                    "save_to": "user://agent/screenshots/g273-inline.png",
                    "max_width": 640,
                },
            )
        return _final("G273_INLINE_OK")

    if "g273-visual" in user_text:
        print(f"G126_MOCK mode=visual tool_count={tool_count}", flush=True)
        if tool_count == 0:
            return _tool_call("call_visual_open", "scene_open", {"path": "res://main.tscn"})
        if tool_count == 1:
            return _tool_call(
                "call_visual_mutate",
                "scene_mutate",
                {
                    "operations": [
                        {
                            "op": "create",
                            "parent": "/root/Main",
                            "type": "CSGBox3D",
                            "name": "AgentStageCrate",
                            "properties": {
                                "position": [-1.0, 0.5, 0.0],
                                "size": [1.0, 1.0, 1.0],
                            },
                        }
                    ],
                },
            )
        if tool_count == 2:
            return _tool_call(
                "call_visual_mutate2",
                "scene_mutate",
                {
                    "operations": [
                        {
                            "op": "create",
                            "parent": "/root/Main",
                            "type": "CSGBox3D",
                            "name": "AgentStageCrate2",
                            "properties": {
                                "position": [1.0, 0.5, 0.0],
                                "size": [1.0, 1.0, 1.0],
                            },
                        },
                        {
                            "op": "set",
                            "node": "/root/Main/AgentMeshCrate",
                            "properties": {
                                "position": [2.2, 0.6, 0.0],
                            },
                        },
                    ],
                },
            )
        if tool_count == 3:
            return _tool_call(
                "call_visual_image",
                "workspace_read",
                {"path": "res://g273_scene.png", "mode": "bytes"},
            )
        return _final("G273_VISUAL_OK")

    if "g231-scene" in user_text:
        print(f"G126_MOCK mode=scene tool_count={tool_count}", flush=True)
        # The scene is mutated through a direct RPC before the turn starts, so
        # this round's first call is the save itself; there are no earlier tool
        # rows in this transcript.
        if tool_count == 0:
            return _tool_call("call_scene_save", "scene_save", {})
        return _final("G231_SCENE_OK")

    if "g126-batch" in user_text:
        print(f"G126_MOCK mode=batch tool_count={tool_count}", flush=True)
        if tool_count == 0:
            return _tool_call(
                "call_batch_write",
                "workspace_batch",
                {
                    "operations": [
                        {
                            "action": "write",
                            "to": "res://g227_llm_batch.txt",
                            "data_base64": "RzIyNyBMTE0gYmF0Y2gK",
                            "overwrite": False,
                            "create_dirs": False,
                        }
                    ],
                },
            )
        if tool_count == 1:
            return _tool_call(
                "call_batch_copy",
                "workspace_batch",
                {
                    "operations": [
                        {
                            "action": "copy",
                            "from": "res://main.gd",
                            "to": "res://g229_copy.txt",
                            "overwrite": False,
                        }
                    ],
                },
            )
        if tool_count == 2:
            return _tool_call(
                "call_batch_move",
                "workspace_batch",
                {
                    "operations": [
                        {
                            "action": "move",
                            "from": "res://g229_move_src.txt",
                            "to": "res://g229_move_dst.txt",
                            "overwrite": False,
                        }
                    ],
                },
            )
        if tool_count == 3:
            return _tool_call(
                "call_batch_delete",
                "workspace_batch",
                {
                    "operations": [
                        {
                            "action": "delete",
                            "from": "res://g229_delete.txt",
                        }
                    ],
                },
            )
        if tool_count == 4:
            return _tool_call(
                "call_batch_binary_copy",
                "workspace_batch",
                {
                    "operations": [
                        {
                            "action": "copy",
                            "from": "res://g130_shot.png",
                            "to": "res://g228_direct.png",
                            "overwrite": False,
                        }
                    ],
                },
            )
        if tool_count == 5:
            return _tool_call(
                "call_batch_project",
                "project_setting",
                {
                    "action": "create",
                    "path": "res://g230_llm_project",
                    "name": "G230 LLM Project",
                    "renderer": "gl_compatibility",
                    "main_scene": "main.tscn",
                },
            )
        return _final("G126_BATCH_OK")

    mode = "budget" if "g126-budget" in user_text else "repair"
    tool_text = "\n".join(
        str(message.get("content", "")) for message in messages if message.get("role") == "tool"
    )
    prompt_text = "\n".join(
        str(message.get("content", "")) for message in messages if message.get("role") != "assistant"
    )
    print(f"G126_MOCK mode={mode} tool_count={tool_count} msgs={len(messages)}", flush=True)

    # Plan repair rewinds the failed attempt out of the transcript, so both the
    # tool row count and the tool text are unreliable step counters. The nudge
    # PlanRunner appends as the trailing system message is the reliable signal:
    # "Repair round N/M" means the plan is repairing, "All plan steps are done"
    # means it wants task.verify, "The plan is complete" means it is finished.
    if mode == "repair":
        if "The plan is complete" in prompt_text:
            return _final("G126_REPAIR_OK")
        if "All plan steps are done" in prompt_text:
            return _tool_call("call_verify", "task_verify", {"results": []})
        if "Repair round" in prompt_text:
            if MOCK_STATE.get("repair_fixed"):
                return _tool_call("call_verify", "task_verify", {"results": []})
            MOCK_STATE["repair_fixed"] = True
            return _tool_call(
                "call_good_patch",
                "workspace_apply_patch",
                {"patch": VALID_PATCH, "dry_run": False},
            )
        if not MOCK_STATE.get("repair_planned"):
            MOCK_STATE["repair_planned"] = True
            return _plan_repair()
        return _tool_call(
            "call_bad_patch",
            "workspace_apply_patch",
            {"patch": "not a patch", "dry_run": False},
        )

    if not MOCK_STATE.get("budget_planned"):
        MOCK_STATE["budget_planned"] = True
        return _plan_budget()
    if "All plan steps are done" in prompt_text:
        return _tool_call("call_verify_budget", "task_verify", {"results": []})
    if "Repair round 1/" in prompt_text:
        return _tool_call("call_read_again", "workspace_read", {"path": "project.godot"})
    if "Repair round 2/" in prompt_text:
        return _tool_call("call_verify_budget", "task_verify", {"results": []})
    if not MOCK_STATE.get("budget_read"):
        MOCK_STATE["budget_read"] = True
        return _tool_call("call_read", "workspace_read", {"path": "project.godot"})
    return _tool_call("call_verify_budget", "task_verify", {"results": []})


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def do_POST(self) -> None:  # noqa: N802 - BaseHTTPRequestHandler API
        length = int(self.headers.get("Content-Length", "0"))
        raw = self.rfile.read(length)
        try:
            body = json.loads(raw.decode("utf-8"))
        except json.JSONDecodeError:
            body = {}
        data = decide(body).encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Cache-Control", "no-cache")
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(data)
        self.wfile.flush()

    def log_message(self, _format: str, *_args: object) -> None:
        return


def _run_mode(
    exe: Path,
    endpoint: str,
    mode: str,
    timeout: float,
    keep: bool,
    *,
    headful: bool = False,
    extra_args: tuple[str, ...] = (),
) -> None:
    tmp = Path(tempfile.mkdtemp(prefix=f"g126-{mode}-"))
    MOCK_STATE.clear()
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid"))
    log_path = tmp / f"g126-{mode}.log"
    try:
        cmd = [
            str(exe),
            "--editor",
        ]
        if not headful:
            cmd.append("--headless")
        cmd.extend(
            [
                "--path",
                str(project),
                "--agent-allow-danger",
                f"--g126-endpoint={endpoint}",
                f"--g126-mode={mode}",
            ]
        )
        cmd.extend(extra_args)
        completed = subprocess.run(
            cmd,
            cwd=project,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=timeout,
        )
        output = (completed.stdout or "") + "\n" + (completed.stderr or "")
        log_path.write_text(output, encoding="utf-8")
        if completed.returncode != 0:
            raise RuntimeError(f"{mode}: editor exited {completed.returncode}\n{output[-6000:]}")
        if mode == "resources":
            for marker in ("G133_RESULT=PASS", "G133_FAILURES=0"):
                if marker not in output:
                    raise RuntimeError(f"{mode}: missing {marker}\n{output[-6000:]}")
            for name in RESOURCE_MARKERS:
                if f"G133_PASS={name}" not in output:
                    raise RuntimeError(f"{mode}: missing G133_PASS={name}\n{output[-6000:]}")
            if "G133_FAIL=" in output:
                raise RuntimeError(f"{mode}: failures in probe\n{output[-6000:]}")
            print(f"G133_RESOURCES_LOG={log_path}")
            return
        if mode == "preview_cache":
            for marker in ("G140_RESULT=PASS", "G140_FAILURES=0"):
                if marker not in output:
                    raise RuntimeError(f"{mode}: missing {marker}\n{output[-6000:]}")
            for name in PREVIEW_MARKERS:
                if f"G140_PASS={name}" not in output:
                    raise RuntimeError(f"{mode}: missing G140_PASS={name}\n{output[-6000:]}")
            if "G140_FAIL=" in output:
                raise RuntimeError(f"{mode}: failures in probe\n{output[-6000:]}")
            print(f"G140_PREVIEW_LOG={log_path}")
            return
        if mode == "tool_retry":
            for marker in ("G132_RESULT=PASS", "G132_FAILURES=0"):
                if marker not in output:
                    raise RuntimeError(f"{mode}: missing {marker}\n{output[-6000:]}")
            for name in TOOL_RETRY_MARKERS:
                if f"G132_PASS={name}" not in output:
                    raise RuntimeError(f"{mode}: missing G132_PASS={name}\n{output[-6000:]}")
            if "G132_FAIL=" in output:
                raise RuntimeError(f"{mode}: failures in probe\n{output[-6000:]}")
            print(f"G132_TOOL_RETRY_LOG={log_path}")
            return
        if mode == "image":
            for marker in ("G130_RESULT=PASS", "G130_FAILURES=0"):
                if marker not in output:
                    raise RuntimeError(f"{mode}: missing {marker}\n{output[-6000:]}")
            for name in IMAGE_MARKERS:
                if f"G130_PASS={name}" not in output:
                    raise RuntimeError(f"{mode}: missing G130_PASS={name}\n{output[-6000:]}")
            if "G130_FAIL=" in output:
                raise RuntimeError(f"{mode}: failures in probe\n{output[-6000:]}")
            print(f"G130_IMAGE_LOG={log_path}")
            return
        if mode == "visual":
            for marker in ("G273_RESULT=PASS", "G273_FAILURES=0"):
                if marker not in output:
                    raise RuntimeError(f"{mode}: missing {marker}\n{output[-6000:]}")
            wanted_visual = list(VISUAL_MARKERS)
            if headful:
                wanted_visual.extend(HEADFUL_VISUAL_MARKERS)
            for name in wanted_visual:
                if f"G273_PASS={name}" not in output:
                    raise RuntimeError(f"{mode}: missing G273_PASS={name}\n{output[-6000:]}")
            if "G273_FAIL=" in output:
                raise RuntimeError(f"{mode}: failures in probe\n{output[-6000:]}")
            print(f"G273_VISUAL_LOG={log_path}")
            return
        if mode == "review_diff":
            for marker in ("G200_RESULT=PASS", "G200_FAILURES=0"):
                if marker not in output:
                    raise RuntimeError(f"{mode}: missing {marker}\n{output[-6000:]}")
            wanted_review = list(REVIEW_DIFF_MARKERS)
            if any("--g207-revert" in arg for arg in extra_args):
                wanted_review = [name for name in wanted_review if not name.startswith("review_apply")]
            for name in wanted_review:
                if f"G200_PASS={name}" not in output:
                    raise RuntimeError(f"{mode}: missing G200_PASS={name}\n{output[-6000:]}")
            if "G200_FAIL=" in output:
                raise RuntimeError(f"{mode}: failures in probe\n{output[-6000:]}")
            print(f"G200_REVIEW_DIFF_LOG={log_path}")
            return
        if mode == "tool_group":
            for marker in ("G201_RESULT=PASS", "G201_FAILURES=0"):
                if marker not in output:
                    raise RuntimeError(f"{mode}: missing {marker}\n{output[-6000:]}")
            for name in TOOL_GROUP_MARKERS:
                if f"G201_PASS={name}" not in output:
                    raise RuntimeError(f"{mode}: missing G201_PASS={name}\n{output[-6000:]}")
            if "G201_FAIL=" in output:
                raise RuntimeError(f"{mode}: failures in probe\n{output[-6000:]}")
            print(f"G201_TOOL_GROUP_LOG={log_path}")
            return
        if mode == "batch":
            for marker in ("G126_RESULT=PASS", "G126_FAILURES=0"):
                if marker not in output:
                    raise RuntimeError(f"{mode}: missing {marker}\n{output[-6000:]}")
            for name in BATCH_MARKERS:
                if f"G126_PASS={name}" not in output:
                    raise RuntimeError(f"{mode}: missing G126_PASS={name}\n{output[-6000:]}")
            if "G126_FAIL=" in output:
                raise RuntimeError(f"{mode}: failures in probe\n{output[-6000:]}")
            written = project / "g227_llm_batch.txt"
            if not written.exists() or "G227 LLM batch" not in written.read_text(encoding="utf-8"):
                raise RuntimeError(f"batch: expected applied file\n{output[-6000:]}")
            if not (project / "g230_created_project" / "project.godot").exists():
                raise RuntimeError(f"batch: expected staged project\n{output[-6000:]}")
            if not (project / "g230_llm_project" / "project.godot").exists():
                raise RuntimeError(f"batch: expected staged LLM project\n{output[-6000:]}")
            if not (project / "g230_staged_resource.tres").exists():
                raise RuntimeError(f"batch: expected staged resource\n{output[-6000:]}")
            print(f"G126_BATCH_LOG={log_path}")
            return
        for marker in ("G126_RESULT=PASS", "G126_FAILURES=0"):
            if marker not in output:
                raise RuntimeError(f"{mode}: missing {marker}\n{output[-6000:]}")
        wanted = REPAIR_MARKERS if mode == "repair" else BUDGET_MARKERS
        for name in wanted:
            if f"G126_PASS={name}" not in output:
                raise RuntimeError(f"{mode}: missing G126_PASS={name}\n{output[-6000:]}")
        if mode == "repair":
            written = project / "g126-repair.txt"
            if not written.exists() or "hello" not in written.read_text(encoding="utf-8"):
                raise RuntimeError(f"repair: expected written file\n{output[-6000:]}")
        print(f"G126_{mode.upper()}_LOG={log_path}")
    finally:
        if not keep:
            shutil.rmtree(tmp, ignore_errors=True)


def run(exe: Path, keep: bool, timeout: float, modes: tuple[str, ...] = ("repair", "budget", "batch")) -> None:
    server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    port = int(server.server_address[1])
    endpoint = f"http://127.0.0.1:{port}/v1/chat/completions"
    try:
        for mode in modes:
            _run_mode(exe, endpoint, mode, timeout, keep)
    finally:
        server.shutdown()
        server.server_close()


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=180.0)
    parser.add_argument("--mode", action="append", choices=("repair", "budget", "batch"))
    args = parser.parse_args()
    if not args.exe.exists():
        print(f"G126_ERROR=missing executable {args.exe}", file=sys.stderr)
        return 2
    modes = tuple(args.mode) if args.mode else ("repair", "budget", "batch")
    try:
        run(args.exe, args.keep, args.timeout, modes)
    except Exception as exc:  # noqa: BLE001 - driver reports the failure
        print(f"G126_RESULT=FAIL: {exc}", file=sys.stderr)
        return 1
    for mode in modes:
        print(f"G126_PLAN_{mode.upper()}=PASS")
    print("G126_RESULT=PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
