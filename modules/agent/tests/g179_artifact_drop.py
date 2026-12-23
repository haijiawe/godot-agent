#!/usr/bin/env python3
"""G179 acceptance driver: drag editor artifacts into the AgentDock composer.

The probe force-drags editor payloads through the real viewport drag/drop path:
files, resources, inspector properties, scene nodes and generic editor data.
It also emits the OS ``files_dropped`` signal over the dock to verify that a
desktop file is staged under ``user://agent/drops`` instead of copied into the
project. Headful runs also capture the drop surface and the filled composer.
"""

from __future__ import annotations

import argparse
import os
import sys
from pathlib import Path

from harness import (
    DEFAULT_EXE,
    ROOT,
    ProjectSandbox,
    copy_evidence,
    require_markers,
    run_editor,
)

FIXTURE = ROOT / "tests" / "fixtures" / "g179-artifact-drop"
USER_DIR_NAME = "g179_artifact_drop_probe"

REQUIRED = [
    "dock_present",
    "overlay_present",
    "chat_input_present",
    "chat_status_present",
    "composer_attachments_present",
    "editor_icon_File",
    "editor_icon_Folder",
    "editor_icon_Node3D",
    "editor_icon_Node",
    "editor_icon_Edit",
    "editor_icon_AudioEffect",
    "editor_icon_AudioBusLayout",
    "editor_icon_Animation",
    "editor_icon_Skeleton3D",
    "editor_icon_Script",
    "editor_icon_Keyboard",
    "editor_icon_Translation",
    "editor_icon_GodotFile",
    "editor_icon_Add",
    "editor_icon_Shader",
    "editor_icon_FileList",
    "composer_placeholder_hint",
    "empty_chip_present",
    "empty_chip_click_fills_input",
    "empty_chip_click_status",
    "file_drag_overlay_visible",
    "file_drag_overlay_covers_dock",
    "file_drop_attachment",
    "file_drop_input_empty",
    "file_drop_one_attachment",
    "file_drop_title",
    "file_drop_subtitle",
    "file_drop_icon",
    "file_drop_icon_rendered",
    "file_drop_status",
    "file_drop_overlay_hidden",
    "dir_drop_text",
    "dir_drop_icon",
    "dir_drop_icon_rendered",
    "resource_drop_text",
    "resource_drop_icon_rendered",
    "property_drop_text",
    "property_drop_title",
    "node_drop_text",
    "generic_drop_text",
    "resource_picker_property_text",
    "sprite_frame_drop_text",
    "favorite_file_drop_text",
    "create_favorite_drop_text",
    "visual_shader_drop_text",
    "remote_root_drop_text",
    "empty_payload_ignored",
    "array_element_drop_text",
    "audio_effect_drop_text",
    "audio_bus_drop_text",
    "animation_track_drop_text",
    "skeleton_bone_drop_text",
    "input_action_drop_text",
    "localization_drop_text",
    "script_drop_text",
    "autoload_drop_text",
    "export_preset_drop_text",
    "export_patch_drop_text",
    "remote_node_drop_text",
    "attachment_close_present",
    "attachment_close_removes_chip",
    "attachment_close_status",
    "os_file_drop_attachment",
    "os_file_drop_input_empty",
    "os_file_drop_one_attachment",
    "os_file_drop_title",
    "os_file_drop_subtitle",
    "os_file_drop_icon",
    "os_file_drop_icon_rendered",
    "os_file_staged",
    "os_file_not_copied",
    "os_dir_drop_title",
    "os_dir_drop_icon",
    "os_dir_drop_icon_rendered",
    "os_dir_drop_attachment",
    "os_dir_staged",
    "tab_drag_ignored",
    "tab_drag_leaves_composer_empty",
    "tab_drag_leaves_no_attachment",
]


def run(
    exe: Path,
    keep: bool,
    timeout: float,
    shot_drop: Path | None,
    shot_filled: Path | None,
    shot_os: Path | None,
    evidence_dir: Path | None,
) -> None:
    with ProjectSandbox(
        FIXTURE,
        prefix="g179-artifact-drop-",
        user_dir_name=USER_DIR_NAME,
        keep=keep,
        log_name="g179-drop.log",
    ) as sandbox:
        assert sandbox.project is not None
        assert sandbox.log_path is not None
        extra: list[str] = []
        if shot_drop is not None:
            shot_drop.parent.mkdir(parents=True, exist_ok=True)
            extra.append(f"--g179-shot-drop={shot_drop.resolve()}")
        if shot_filled is not None:
            shot_filled.parent.mkdir(parents=True, exist_ok=True)
            extra.append(f"--g179-shot-filled={shot_filled.resolve()}")
        if shot_os is not None:
            shot_os.parent.mkdir(parents=True, exist_ok=True)
            extra.append(f"--g179-shot-os={shot_os.resolve()}")

        result = run_editor(
            exe,
            sandbox.project,
            extra_args=extra,
            timeout=timeout,
            log_path=sandbox.log_path,
        )
        result.require_success()
        required = list(REQUIRED)
        if shot_drop is not None:
            required.append("shot_drop_saved")
        if shot_filled is not None:
            required.append("shot_filled_saved")
        if shot_os is not None:
            required.append("os_shot_saved")
        require_markers(result.output, "G179", required)

        for shot in (shot_drop, shot_filled, shot_os):
            if shot is not None and not shot.exists():
                raise RuntimeError(f"screenshot was not written: {shot}")

        copy_evidence(sandbox.log_path, evidence_dir, "artifact-drop.log")
        print(f"G179_CHECKS={len(required)}")
        print(f"G179_LOG={sandbox.log_path}")
        if keep:
            print(f"G179_PROJECT={sandbox.project}")
            print(f"G179_USER_DIR={sandbox.user_dir}")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--timeout", type=float, default=180.0)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument(
        "--headless", action="store_true", help="Not supported: the drag/drop path needs a real editor window."
    )
    parser.add_argument("--shot-drop", type=Path)
    parser.add_argument("--shot-filled", type=Path)
    parser.add_argument("--shot-os", type=Path)
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    if args.headless:
        parser.error("G179 uses the real viewport drag/drop path; omit --headless.")
    if sys.platform.startswith("linux") and not os.environ.get("G179_RUN_LINUX"):
        # Viewport::_update_mouse_over() resolves the native window from
        # DisplayServer's window-under-mouse; a bare Xvfb with no window manager
        # never reports one, so synthetic drag motions cannot set target_control.
        print(
            "PROBE_SKIP G179 synthetic viewport drag/drop needs a native window manager; "
            "set G179_RUN_LINUX=1 to force it"
        )
        return 0
    run(args.exe, args.keep, args.timeout, args.shot_drop, args.shot_filled, args.shot_os, args.evidence_dir)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
