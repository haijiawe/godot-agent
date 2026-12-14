#!/usr/bin/env python3
"""G292: staged writes must be finishable by a tool call, not by clicking the dock.

Run-1 of G291 exposed the gap: workspace.write answered staged=true/written=false
and the only way to land the bytes was the review panel's 保留 button, which the
model had to discover through editor.ui_query and burned its step budget on.
This test pins the contract:

  workspace.write  -> staged, not on disk, reply names changes.keep
  changes.keep     -> bytes land, pending drops to 0, resource.query sees the
                      script immediately (EditorFileSystem.update_file)
  workspace.write  -> changes.revert -> staged file dropped, disk untouched
  workspace.batch  -> mkdir accepts `path` as a synonym of `to`
"""

from __future__ import annotations

import argparse
import shutil
import sys
import tempfile
from pathlib import Path

sys.stdout.reconfigure(encoding="utf-8")

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "benchmarks"))
from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402

PASSED = 0
FAILED = 0


def check(name: str, condition: bool, detail: object = "") -> None:
    global PASSED, FAILED
    if condition:
        PASSED += 1
        print(f"PASS {name}")
    else:
        FAILED += 1
        print(f"FAIL {name} {detail}")


def call(engine: V2Engine, name: str, args: dict, *, dry_run: bool = False, confirm: bool = False,
         stage: bool = False) -> dict:
    params = {"name": name, "arguments": args, "dry_run": dry_run}
    if confirm:
        params["confirm"] = True
    if stage:
        params["stage_writes"] = True
    reply = engine.call("tools/call", params)
    if "error" in reply:
        return {"ok": False, "code": "rpc_error", "message": str(reply["error"]), "data": {}}
    return reply["result"]["structuredContent"]


SCRIPT = """extends Node2D
## staged-write probe

func _ready() -> void:
	pass
"""


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    args = parser.parse_args()

    root = Path(tempfile.mkdtemp(prefix="g292-changes-"))
    project = root / "project"
    try:
        shutil.copytree(REPO / "tests" / "fixtures" / "g76-project", project,
                        ignore=shutil.ignore_patterns(".godot", "*.uid"))
        with V2Engine(exe=args.exe, project=project, token="g292changes", headless=True) as engine:
            listed = engine.call("tools/list", {}).get("result", {}).get("tools", [])
            names = {tool.get("name") for tool in listed}
            check("tools_list_has_changes", {"changes.keep", "changes.revert"} <= names,
                  sorted(n for n in names if str(n).startswith("changes.")))
            # The surface grows every milestone, so an exact count is a moving
            # target that says nothing about correctness. What must hold: the list
            # is non-empty, every name is unique and namespaced.
            check("tools_list_count", bool(listed) and len(names) == len(listed)
                  and all("." in str(n) for n in names), len(listed))

            mkdir = call(engine, "workspace.batch", {
                "operations": [{"action": "mkdir", "path": "g292probe"}],
            }, confirm=True)
            check("batch_mkdir_path_alias", mkdir.get("ok") is True and
                  (project / "g292probe").is_dir(), mkdir)

            written = call(engine, "workspace.write", {
                "path": "g292probe/probe.gd", "content": SCRIPT,
            }, confirm=True, stage=True)
            data = written.get("data", {})
            check("write_staged", written.get("ok") is True and data.get("staged") is True, written)
            check("write_not_on_disk", not (project / "g292probe" / "probe.gd").exists(), data)
            check("write_names_next_tool", "changes.keep" in str(data.get("next", "")), data.get("next"))
            check("write_reports_pending", int(data.get("pending", 0)) >= 1, data.get("pending"))

            missing = call(engine, "resource.query", {"path": "res://g292probe/probe.gd"})
            check("staged_resource_not_visible", missing.get("ok") is False, missing.get("code"))

            kept = call(engine, "changes.keep", {}, confirm=True)
            check("keep_applies", kept.get("ok") is True and int(kept.get("data", {}).get("applied", 0)) >= 1, kept)
            check("keep_pending_zero", int(kept.get("data", {}).get("pending", -1)) == 0, kept.get("data"))
            on_disk = project / "g292probe" / "probe.gd"
            check("keep_writes_disk", on_disk.exists() and "staged-write probe" in on_disk.read_text(encoding="utf-8", errors="replace"),
                  on_disk.stat().st_size if on_disk.exists() else -1)

            visible = call(engine, "resource.query", {"path": "res://g292probe/probe.gd"})
            check("keep_refreshes_editor_filesystem",
                  visible.get("ok") is True and visible.get("data", {}).get("type") == "GDScript", visible)

            again = call(engine, "workspace.write", {
                "path": "g292probe/discard.gd", "content": SCRIPT,
            }, confirm=True, stage=True)
            check("write_second_staged", again.get("data", {}).get("staged") is True, again.get("data"))
            reverted = call(engine, "changes.revert", {}, confirm=True)
            check("revert_drops_staged", reverted.get("ok") is True and
                  int(reverted.get("data", {}).get("pending", -1)) == 0, reverted)
            check("revert_keeps_disk_clean", not (project / "g292probe" / "discard.gd").exists(), None)

            dry = call(engine, "changes.keep", {}, dry_run=True)
            check("keep_dry_run", dry.get("ok") is True and dry.get("data", {}).get("dry_run") is True, dry)

            print(f"G292_RESULT={'PASS' if FAILED == 0 else 'FAIL'} passed={PASSED} failed={FAILED}", flush=True)
            return 0 if FAILED == 0 else 1
    finally:
        shutil.rmtree(root, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main())
