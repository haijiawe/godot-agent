#!/usr/bin/env python3
"""G166 acceptance driver: Workbench layout refactor.

The probe checks the hidden TabContainer bar, the two-row workspace switcher,
the horizontal session strip, page headers and the two-column team cards.
Headful runs also write one chat screenshot and one team screenshot.
"""

from __future__ import annotations

import argparse
from pathlib import Path

from harness import (
    DEFAULT_EXE,
    ROOT,
    ProjectSandbox,
    copy_evidence,
    require_markers,
    run_editor,
)

FIXTURE = ROOT / "tests" / "fixtures" / "g166-workbench-layout"
USER_DIR_NAME = "g166_workbench_layout_probe"

REQUIRED = [
    "host_present", "engine_mode_set", "brand_chinese", "float_button_removed",
    "sidecar_removed", "dock_same_window", "dock_on_right_side",
    "dock_side_locked", "dock_left_slot_blocked", "dock_right_slot_allowed",
    "tabs_present",
    "tabs_bar_hidden", "tabs_chinese_titles", "nav_present", "nav_button_count",
    "nav_single_row", "nav_compact_height", "nav_starts_on_chat", "tabs_start_on_chat",
    "nav_switches_team", "nav_team_selected", "chat_sidebar_present",
    "dock_tab_bar_visible", "dock_tab_bar_size", "dock_primary_tabs_present",
    "dock_chat_visible", "dock_tab_tracks_hidden_nav", "dock_chat_click",
    "dock_review_click", "dock_more_present", "dock_more_switches_assets",
    "dock_more_active_title", "dock_restored_team",
    "layout_default_top_bar_visible", "layout_default_rail_hidden",
    "layout_default_body_visible", "layout_bottom_bar_below_tabs",
    "layout_icon_rail_visible", "layout_icon_rail_hides_top",
    "layout_text_sidebar_width", "layout_text_sidebar_all_pages",
    "layout_restores_top",
    "chat_composer_present",
    "game_context_bar_present", "game_context_labels", "game_context_chip_count", "game_action_count",
    "game_action_prompt", "game_context_attach",
    "chat_empty_capability_cards", "chat_body_scrolls", "chat_composer_visible",
    "chat_statusbar_present", "chat_status_below_composer", "chat_status_meta_present",
    "g199_header_compact", "g199_session_title", "g199_nav_visual_hidden",
    "g205_preference_menu_item", "g218_preference_popup_visible",
    "g218_preference_popup_sized", "g218_preference_popup_body", "g206_single_scroll",
    "g207_approval_pinned", "g207_revert_button_present",
    "g208_workbench_surface_present", "g208_workbench_auto_resume",
    "g208_workbench_opens_context_view",
    "g208_workbench_back_present", "g208_workbench_back_returns_to_chat",
    "g209_workbench_progress_present", "g209_workbench_queue_action",
    "g212_team_rows_present",
    "g209_workbench_next_present", "g210_session_title_visible",
    "g199_chat_input_multiline", "g199_session_meta_present",
    "g231_composer_grows", "g231_composer_capped",
    "g199_action_menu_present", "g199_composer_hint_present",
    "g199_changes_detail_present", "g199_team_strip_present",
    "g199_approval_card_present",
    "g199_history_starts_hidden", "g199_history_overlay_hidden",
    "g199_history_scrim_present", "g199_history_button_present",
    "g199_history_toggle_shows", "g199_history_drawer_size",
    "g199_history_list_items", "g199_history_toggle_hides",
    "g199_review_files_present",
    "g199_review_status_present",
    "g199_review_split_present", "g199_review_selected_present",
    "g220_review_apply_state",
    "g221_review_ask_state",
    "g199_composer_toolbar_present", "g199_tier_in_composer",
    "g199_model_in_composer", "g199_model_visible", "g199_pending_bar_hidden",
    "g199_changes_bar_hidden",
    "page_headers_present", "team_cards_present",
    "team_cards_two_columns", "team_cards_roster", "team_engine_core_card",
    "team_card_role_chinese", "team_card_task_line", "team_scrolls", "team_log_reachable",
    "tier_button_present", "tier_chinese_menu", "tier_initial_danger",
    "tier_badge_danger", "tier_switch_readonly", "tier_badge_readonly",
    "tier_switch_write", "tier_badge_write", "tier_write_tools_expand",
    "tier_full_confirm_present", "tier_full_waits_for_confirm", "tier_full_confirmed",
    "tier_switch_readonly_again", "tier_badge_readonly_again",
]


def run(exe: Path, keep: bool, timeout: float, headful: bool,
        shot_chat: Path | None, shot_team: Path | None,
        shot_history: Path | None, shot_review: Path | None,
        shot_workbench: Path | None, shot_preference: Path | None,
        shot_layout_bottom: Path | None, shot_layout_rail_icons: Path | None,
        shot_layout_rail_labels: Path | None,
        evidence_dir: Path | None) -> None:
    with ProjectSandbox(
        FIXTURE,
        prefix="g166-workbench-layout-",
        user_dir_name=USER_DIR_NAME,
        keep=keep,
        log_name="g166-layout.log",
    ) as sandbox:
        assert sandbox.project is not None
        assert sandbox.log_path is not None
        extra = ["--agent-allow-danger"]
        if not headful:
            extra.append("--headless")
        for shot, prefix in ((shot_chat, "--g166-shot-chat="),
                             (shot_team, "--g166-shot-team="),
                             (shot_history, "--g166-shot-history="),
                             (shot_review, "--g166-shot-review="),
                             (shot_workbench, "--g166-shot-workbench="),
                             (shot_preference, "--g166-shot-preference="),
                             (shot_layout_bottom, "--g166-shot-layout-bottom="),
                             (shot_layout_rail_icons, "--g166-shot-layout-rail-icons="),
                             (shot_layout_rail_labels, "--g166-shot-layout-rail-labels=")):
            if headful and shot is not None:
                shot.parent.mkdir(parents=True, exist_ok=True)
                extra.append(f"{prefix}{shot.resolve()}")

        result = run_editor(
            exe,
            sandbox.project,
            extra_args=extra,
            timeout=timeout,
            log_path=sandbox.log_path,
        )
        result.require_success()
        required = list(REQUIRED)
        if headful:
            if shot_chat is not None:
                required.append("shot_chat_saved")
            if shot_team is not None:
                required.append("shot_team_saved")
            if shot_history is not None:
                required.append("shot_history_saved")
            if shot_review is not None:
                required.append("shot_review_saved")
            if shot_workbench is not None:
                required.append("g208_workbench_shot_saved")
            if shot_preference is not None:
                required.append("g218_preference_shot_saved")
            if shot_layout_bottom is not None:
                required.append("layout_bottom_shot_saved")
            if shot_layout_rail_icons is not None:
                required.append("layout_rail_icons_shot_saved")
            if shot_layout_rail_labels is not None:
                required.append("layout_rail_labels_shot_saved")
        require_markers(result.output, "G166", required)
        for shot in (shot_chat, shot_team, shot_history, shot_review, shot_workbench,
                     shot_preference, shot_layout_bottom, shot_layout_rail_icons,
                     shot_layout_rail_labels):
            if headful and shot is not None and not shot.exists():
                raise RuntimeError(f"screenshot was not written: {shot}")

        copy_evidence(sandbox.log_path, evidence_dir, "layout.log")
        print(f"G166_CHECKS={len(required)}")
        print(f"G166_LOG={sandbox.log_path}")
        if keep:
            print(f"G166_PROJECT={sandbox.project}")
            print(f"G166_USER_DIR={sandbox.user_dir}")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=180.0)
    parser.add_argument("--headful", action="store_true")
    parser.add_argument("--shot-chat", type=Path)
    parser.add_argument("--shot-team", type=Path)
    parser.add_argument("--shot-history", type=Path)
    parser.add_argument("--shot-review", type=Path)
    parser.add_argument("--shot-workbench", type=Path)
    parser.add_argument("--shot-preference", type=Path)
    parser.add_argument("--shot-layout-bottom", type=Path)
    parser.add_argument("--shot-layout-rail-icons", type=Path)
    parser.add_argument("--shot-layout-rail-labels", type=Path)
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    run(args.exe, args.keep, args.timeout, args.headful, args.shot_chat, args.shot_team,
        args.shot_history, args.shot_review, args.shot_workbench, args.shot_preference,
        args.shot_layout_bottom, args.shot_layout_rail_icons, args.shot_layout_rail_labels,
        args.evidence_dir)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
