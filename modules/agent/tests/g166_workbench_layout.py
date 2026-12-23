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
    "host_present",
    "engine_mode_set",
    "brand_chinese",
    "float_button_removed",
    "sidecar_removed",
    "dock_same_window",
    "dock_on_right_side",
    "dock_side_locked",
    "dock_left_slot_blocked",
    "dock_right_slot_allowed",
    "tabs_present",
    "nav_present",
    "tabs_chinese_titles",
    "team_badge_present",
    "team_context_bar_visible",
    "team_context_bar_full_width",
    "team_context_text_present",
    "team_context_text_width",
    "chat_sidebar_present",
    "single_scheme_no_dock_tab_bar",
    "single_scheme_no_dock_rail",
    "single_scheme_page_column_visible",
    "single_scheme_returns_chat",
    "single_scheme_menu_no_layout_trials",
    "single_scheme_menu_no_workspace_tabs",
    "single_scheme_header_actions",
    "layout_trials_removed",
    "chat_composer_present",
    "game_context_bar_present",
    "game_context_labels",
    "game_context_chip_count",
    "game_action_count",
    "game_context_attach",
    "game_context_chips_clickable",
    "game_context_add_present",
    "game_context_toggle_hide",
    "game_context_toggle_restores",
    "game_context_remove_button",
    "game_context_remove_hides",
    "game_context_toggle_restores_after_remove",
    "game_context_chip_click_status",
    "g232_changes_review_present",
    "g232_changes_review_keeps_chat",
    "g233_view_output_button",
    "g233_view_output_opens_editor",
    "dock_resize_handle_present",
    "dock_width_in_range",
    "dock_width_drag_resizes_or_clamps",
    "dock_width_double_click_reset",
    "region_labels_toggle_present",
    "region_labels_show",
    "region_labels_hide",
    "game_action_prompt",
    "chat_empty_capability_cards",
    "chat_body_scrolls",
    "chat_composer_visible",
    "chat_statusbar_present",
    "chat_status_below_composer",
    "chat_status_meta_present",
    "g199_header_compact",
    "g199_session_title",
    "g199_nav_visual_hidden",
    "g205_preference_menu_item",
    "g218_preference_popup_visible",
    "g218_preference_popup_sized",
    "g218_preference_popup_body",
    "g206_single_scroll",
    "g207_approval_pinned",
    "g207_revert_button_present",
    "g208_workbench_surface_present",
    "g208_workbench_auto_resume",
    "g232_team_overlay_present",
    "g208_workbench_opens_as_drawer",
    "g232_team_drawer_size",
    "g232_team_drawer_keeps_chat",
    "g232_team_drawer_inside_dock",
    "g232_team_drawer_title",
    "g232_team_drawer_reopens",
    "g232_team_scrim_closes",
    "g208_workbench_back_present",
    "g208_workbench_back_returns_to_chat",
    "g209_workbench_progress_present",
    "g209_workbench_queue_action",
    "g212_team_rows_present",
    "g209_workbench_next_present",
    "g210_session_title_visible",
    "g240_hub_rows_44",
    "g240_hub_empty_meta",
    "g240_hub_breadcrumb",
    "g240_hub_entry_opens_page",
    "g240_workbench_title_stable",
    "g240_page_breadcrumb",
    "g240_panel_back_hit_target",
    "g240_panel_back_returns_hub",
    "g199_chat_input_multiline",
    "g199_session_meta_present",
    "g231_composer_grows",
    "g231_composer_capped",
    "g199_action_menu_present",
    "g199_composer_hint_present",
    "g199_changes_detail_present",
    "g199_team_strip_present",
    "g199_approval_card_present",
    "g199_history_starts_hidden",
    "g199_history_overlay_hidden",
    "g199_history_scrim_present",
    "g199_history_button_present",
    "g199_history_toggle_shows",
    "g199_history_drawer_size",
    "g199_history_list_items",
    "g199_history_toggle_hides",
    "g199_review_files_present",
    "g199_review_status_present",
    "g199_review_split_present",
    "g199_review_selected_present",
    "g220_review_apply_state",
    "g221_review_ask_state",
    "g199_composer_toolbar_present",
    "g199_tier_in_composer",
    "g199_model_in_composer",
    "g199_model_visible",
    "g199_pending_bar_hidden",
    "g199_changes_bar_hidden",
    "page_headers_present",
    "team_cards_present",
    "team_cards_columns_fit",
    "team_cards_roster",
    "team_engine_core_card",
    "team_card_role_chinese",
    "team_card_task_line",
    "team_scrolls",
    "team_log_reachable",
    "team_empty_activity_hidden",
    "team_log_toggle_present",
    "team_log_collapsed_default",
    "team_log_expands",
    "tier_button_present",
    "tier_chinese_menu",
    "tier_initial_danger",
    "tier_badge_danger",
    "tier_switch_readonly",
    "tier_badge_readonly",
    "tier_switch_write",
    "tier_badge_write",
    "tier_write_tools_expand",
    "tier_full_confirm_present",
    "tier_full_waits_for_confirm",
    "tier_full_confirmed",
    "tier_switch_readonly_again",
    "tier_badge_readonly_again",
]


def run(
    exe: Path,
    keep: bool,
    timeout: float,
    headful: bool,
    shot_chat: Path | None,
    shot_team: Path | None,
    shot_history: Path | None,
    shot_review: Path | None,
    shot_workbench: Path | None,
    shot_preference: Path | None,
    shot_regions: Path | None,
    shot_page: Path | None,
    shot_narrow_hub: Path | None,
    shot_narrow_team: Path | None,
    evidence_dir: Path | None,
) -> None:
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
        for shot, prefix in (
            (shot_chat, "--g166-shot-chat="),
            (shot_team, "--g166-shot-team="),
            (shot_history, "--g166-shot-history="),
            (shot_review, "--g166-shot-review="),
            (shot_workbench, "--g166-shot-workbench="),
            (shot_preference, "--g166-shot-preference="),
            (shot_regions, "--g166-shot-regions="),
            (shot_page, "--g166-shot-page="),
            (shot_narrow_hub, "--g166-shot-narrow-hub="),
            (shot_narrow_team, "--g166-shot-narrow-team="),
        ):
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
            required.extend([
                "g241_narrow_width_360",
                "g241_narrow_header_fits",
                "g241_narrow_context_fits",
                "g241_narrow_composer_fits",
                "g241_narrow_model_button_present",
                "g241_narrow_model_popup_opens",
                "g241_narrow_model_popup_fits",
                "g241_narrow_model_back_hit",
                "g241_narrow_model_search_visible",
                "g241_narrow_model_row_height",
                "g241_narrow_model_popup_esc_closes",
                "g241_narrow_hub_opens",
                "g241_narrow_hub_rows_fit",
                "g241_narrow_hub_head_fits",
                "g241_narrow_team_opens",
                "g241_narrow_team_actions_fit",
                "g241_narrow_roster_one_column",
                "g241_narrow_roster_cards_fit",
                "g241_narrow_reset_width",
            ])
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
            if shot_regions is not None:
                required.append("shot_regions_saved")
            if shot_page is not None:
                required.append("shot_page_saved")
            if shot_narrow_hub is not None:
                required.append("shot_narrow_hub_saved")
            if shot_narrow_team is not None:
                required.append("shot_narrow_team_saved")
        require_markers(result.output, "G166", required)
        for shot in (
            shot_chat,
            shot_team,
            shot_history,
            shot_review,
            shot_workbench,
            shot_preference,
            shot_regions,
            shot_page,
            shot_narrow_hub,
            shot_narrow_team,
        ):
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
    parser.add_argument("--shot-regions", type=Path)
    parser.add_argument("--shot-page", type=Path)
    parser.add_argument("--shot-narrow-hub", type=Path)
    parser.add_argument("--shot-narrow-team", type=Path)
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    run(
        args.exe,
        args.keep,
        args.timeout,
        args.headful,
        args.shot_chat,
        args.shot_team,
        args.shot_history,
        args.shot_review,
        args.shot_workbench,
        args.shot_preference,
        args.shot_regions,
        args.shot_page,
        args.shot_narrow_hub,
        args.shot_narrow_team,
        args.evidence_dir,
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
