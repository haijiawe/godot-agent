#!/usr/bin/env python3
"""G294: tool-surface ergonomics found in the G293 real-model runs.

Four defects, each reproduced from a real model's call log:

1. engine.object advertised `kind/name` in its schema but every handle-taking
   action demanded a positive integer, so a singleton could never be reached.
2. runtime.run's summary said "…or stop" while the dispatcher answered
   unsupported_action for action=stop.
3. runtime.object inspect/get/set/call only took a handle; a node path — the
   only address a model can see — was rejected.
4. workspace.apply_patch only accepted strict unified diffs; the OpenAI
   "*** Update File / @@ without numbers" shape failed as invalid_patch.
"""

from __future__ import annotations

import argparse
import json
import shutil
import sys
import tempfile
import time
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "benchmarks"))
from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    args = parser.parse_args()

    root = Path(tempfile.mkdtemp(prefix="g294-ergonomics-"))
    project = root / "project"
    failures: list[str] = []
    checks = 0

    def check(name: str, condition: bool, detail: object = "") -> None:
        nonlocal checks
        checks += 1
        if not condition:
            failures.append(f"{name}: {detail}")
        print(("PASS " if condition else "FAIL ") + name + ("" if condition else f" -> {detail}"))

    def failure_of(engine: V2Engine, name: str, tool_args: dict, *, confirm: bool = False) -> dict:
        reply = engine.call("tools/call", {"name": name, "arguments": tool_args,
                                          "dry_run": False, "confirm": confirm})
        if "error" in reply:
            return {"ok": False, "code": "jsonrpc", "message": str(reply["error"]), "data": {}}
        return reply["result"]["structuredContent"]

    try:
        # A bare project on purpose: the g4 fixture ships an editor addon that
        # starts and stops its own game run at startup, which races this test's
        # run and can tear the external bridge down mid-call.
        shutil.copytree(REPO / "tests" / "fixtures" / "g291-breakout-start", project,
                        ignore=shutil.ignore_patterns(".godot", "*.uid"))

        with V2Engine(exe=args.exe, project=project, token="g294erg") as engine:
            print(f"EDITOR_LOG={engine.log_path}")

            # 1. engine.object selector by name (no handle).
            singleton = engine.tool("engine.object", {"action": "inspect", "name": "RenderingServer"})
            data = singleton.get("data", {})
            check("engine_object_singleton_by_name", data.get("class") == "RenderingServer", data)
            check("engine_object_selector_handle", int(data.get("handle", 0)) > 0, data)

            created = engine.tool("scene.create", {"path": "res://main.tscn", "root_type": "Node2D",
                                                   "root_name": "Main"})
            check("scene_created", bool(created.get("ok")), created)
            opened = engine.tool("scene.open", {"path": "res://main.tscn"})
            check("scene_opened", bool(opened.get("ok")), opened)

            by_path = engine.tool("engine.object", {"action": "inspect", "path": "/root/Main"}, dry_run=True)
            check("engine_object_node_by_path", by_path["data"].get("class") == "Node2D", by_path)

            no_selector = failure_of(engine, "engine.object", {"action": "inspect"})
            check("engine_object_no_selector", no_selector.get("code") == "invalid_params", no_selector)
            check("engine_object_no_selector_fix",
                  "name" in str((no_selector.get("data") or {}).get("fix", "")), no_selector)

            # 2. apply_patch: OpenAI-style blocks, fuzzy hunks, miscounted headers.
            add_patch = (
                "*** Begin Patch\n"
                "*** Add File: notes.txt\n"
                "第一行\n"
                "第二行\n"
                "*** End Patch\n"
            )
            added = engine.tool("workspace.apply_patch", {"patch": add_patch}, confirm=True)
            check("patch_add_file_applied", bool(added.get("data", {}).get("applied")), added)
            content = (project / "notes.txt").read_text(encoding="utf-8")
            check("patch_add_file_text", content == "第一行\n第二行\n", repr(content))

            update_patch = (
                "*** Begin Patch\n"
                "*** Update File: notes.txt\n"
                "@@\n"
                " 第一行\n"
                "-第二行\n"
                "+第二行改过\n"
                "*** End Patch\n"
            )
            updated = engine.tool("workspace.apply_patch", {"patch": update_patch}, confirm=True)
            check("patch_fuzzy_update_applied", bool(updated.get("data", {}).get("applied")), updated)
            content = (project / "notes.txt").read_text(encoding="utf-8")
            check("patch_fuzzy_update_text", content == "第一行\n第二行改过\n", repr(content))
            check("patch_fuzzy_note", bool(updated.get("data", {}).get("normalized")), updated)

            miscount_patch = (
                "--- a/notes.txt\n"
                "+++ b/notes.txt\n"
                "@@ -1,99 +1,99 @@\n"
                " 第一行\n"
                "-第二行改过\n"
                "+第三行\n"
            )
            miscounted = engine.tool("workspace.apply_patch", {"patch": miscount_patch}, confirm=True)
            check("patch_miscount_applied", bool(miscounted.get("data", {}).get("applied")), miscounted)
            content = (project / "notes.txt").read_text(encoding="utf-8")
            check("patch_miscount_text", content == "第一行\n第三行\n", repr(content))
            notes = " ".join(str(n) for n in (miscounted.get("data", {}).get("normalized") or []))
            check("patch_miscount_note", "corrected" in notes, notes)

            delete_patch = "*** Begin Patch\n*** Delete File: notes.txt\n*** End Patch\n"
            deleted = engine.tool("workspace.apply_patch", {"patch": delete_patch}, confirm=True)
            check("patch_delete_applied", bool(deleted.get("data", {}).get("applied")), deleted)
            check("patch_delete_gone", not (project / "notes.txt").exists(), "notes.txt still exists")

            strict = engine.tool("workspace.apply_patch", {
                "patch": "--- /dev/null\n+++ b/strict.txt\n@@ -0,0 +1,1 @@\n+strict\n",
            }, confirm=True)
            check("strict_diff_still_works", bool(strict.get("data", {}).get("applied")), strict)
            check("strict_diff_text", (project / "strict.txt").read_text(encoding="utf-8") == "strict\n",
                  repr((project / "strict.txt").read_text(encoding="utf-8")))

            # 2b. A numbered hunk whose line number is off by a few lines: the
            # quoted lines are all real, so the hunk is found by content and the
            # slide is reported instead of failing the whole patch.
            (project / "shift.txt").write_text("l0\nl1\nl2\nl3\nl4\nl5\nl6\nl7\n", encoding="utf-8")
            offset_patch = (
                "--- a/shift.txt\n"
                "+++ b/shift.txt\n"
                "@@ -1,2 +1,2 @@\n"
                " l4\n"
                "-l5\n"
                "+l5x\n"
            )
            shifted = engine.tool("workspace.apply_patch", {"patch": offset_patch}, confirm=True)
            check("patch_offset_applied", bool(shifted.get("data", {}).get("applied")), shifted)
            shift_content = (project / "shift.txt").read_text(encoding="utf-8")
            check("patch_offset_text", shift_content == "l0\nl1\nl2\nl3\nl4\nl5x\nl6\nl7\n", repr(shift_content))
            offset_notes = shifted.get("data", {}).get("fuzz") or []
            check("patch_offset_reported",
                  any(int(n.get("offset", 0)) == 4 and int(n.get("fuzz", -1)) == 0 for n in offset_notes),
                  offset_notes)

            # 2c. Fuzz: context lines are matched whitespace-tolerantly (1:
            # trimmed, 2: internal whitespace collapsed); the changed line is
            # still exact, so the hunk lands and the fuzz level is reported.
            # The file's own context line is kept, not the patch's variant.
            (project / "fuzz.txt").write_text("alpha\nbeta\nold\ngamma\n", encoding="utf-8")
            fuzz_patch = (
                "--- a/fuzz.txt\n"
                "+++ b/fuzz.txt\n"
                "@@ -1,3 +1,3 @@\n"
                "   alpha  \n"
                " beta\n"
                "-old\n"
                "+new\n"
            )
            fuzzed = engine.tool("workspace.apply_patch", {"patch": fuzz_patch}, confirm=True)
            check("patch_fuzz_applied", bool(fuzzed.get("data", {}).get("applied")), fuzzed)
            fuzz_content = (project / "fuzz.txt").read_text(encoding="utf-8")
            check("patch_fuzz_text", fuzz_content == "alpha\nbeta\nnew\ngamma\n", repr(fuzz_content))
            fuzz_notes = fuzzed.get("data", {}).get("fuzz") or []
            check("patch_fuzz_reported",
                  any(int(n.get("fuzz", 0)) == 1 and int(n.get("offset", -1)) == 0 for n in fuzz_notes),
                  fuzz_notes)

            (project / "fuzz2.txt").write_text("var a = 1\nold\n", encoding="utf-8")
            fuzz2_patch = (
                "--- a/fuzz2.txt\n"
                "+++ b/fuzz2.txt\n"
                "@@ -1,2 +1,2 @@\n"
                " var\ta  =  1\n"
                "-old\n"
                "+new\n"
            )
            fuzzed2 = engine.tool("workspace.apply_patch", {"patch": fuzz2_patch}, confirm=True)
            check("patch_fuzz2_applied", bool(fuzzed2.get("data", {}).get("applied")), fuzzed2)
            fuzz2_content = (project / "fuzz2.txt").read_text(encoding="utf-8")
            check("patch_fuzz2_text", fuzz2_content == "var a = 1\nnew\n", repr(fuzz2_content))
            fuzz2_notes = fuzzed2.get("data", {}).get("fuzz") or []
            check("patch_fuzz2_reported",
                  any(int(n.get("fuzz", 0)) == 2 for n in fuzz2_notes), fuzz2_notes)

            # Different words in a context line are never forgiven (unlike
            # whitespace), so a patch that quotes the wrong context conflicts.
            (project / "fuzz.txt").write_text("alpha-drifted\nbeta\nold\ngamma\n", encoding="utf-8")
            wrong_context = failure_of(engine, "workspace.apply_patch", {"patch": fuzz_patch}, confirm=True)
            check("patch_fuzz_wrong_context_strict",
                  not wrong_context.get("ok") and wrong_context.get("code") == "conflict", wrong_context)
            check("patch_fuzz_wrong_context_untouched",
                  (project / "fuzz.txt").read_text(encoding="utf-8") == "alpha-drifted\nbeta\nold\ngamma\n",
                  repr((project / "fuzz.txt").read_text(encoding="utf-8")))

            # A changed line in the body is never forgiven, even when the
            # surrounding context only matches at a fuzz level.
            (project / "fuzz.txt").write_text("alpha\nbeta\nother\ngamma\n", encoding="utf-8")
            strict_body = failure_of(engine, "workspace.apply_patch", {"patch": fuzz_patch}, confirm=True)
            check("patch_fuzz_changed_line_strict",
                  not strict_body.get("ok") and strict_body.get("code") == "conflict", strict_body)
            check("patch_fuzz_changed_line_untouched",
                  (project / "fuzz.txt").read_text(encoding="utf-8") == "alpha\nbeta\nother\ngamma\n",
                  repr((project / "fuzz.txt").read_text(encoding="utf-8")))

            # 3. runtime: start a real game, address a node by path, stop it.
            started = engine.tool("runtime.run", {
                "action": "start", "scene": "res://main.tscn",
                "timeout_ms": 30000,
            })
            run_id = str(started.get("data", {}).get("run_id", ""))
            check("runtime_started", bool(run_id), started)
            status = ""
            deadline = time.monotonic() + 30
            while time.monotonic() < deadline:
                queried = engine.tool("runtime.run", {"action": "query", "run_id": run_id})
                status = str(queried.get("data", {}).get("status", ""))
                if status in ("ready", "exited", "timeout", "stopped"):
                    break
                time.sleep(0.1)
            check("runtime_ready", status == "ready", status)

            if status == "ready":
                root_inspect = engine.tool("runtime.object", {"action": "inspect", "run_id": run_id,
                                                              "path": "/root"}, dry_run=True)
                check("runtime_object_by_path", bool(root_inspect.get("data", {}).get("handle")), root_inspect)
                check("runtime_object_by_path_class",
                      root_inspect["data"].get("class") == "Window", root_inspect.get("data", {}))

                no_path = failure_of(engine, "runtime.object", {"action": "inspect", "run_id": run_id})
                check("runtime_object_no_handle", no_path.get("code") == "invalid_params", no_path)

                stopped = engine.tool("runtime.run", {"action": "stop", "run_id": run_id})
                check("runtime_stop_action", str(stopped.get("data", {}).get("status", "")) in
                      ("stopped", "exited"), stopped)
            else:
                engine.tool("runtime.run", {"action": "query", "run_id": run_id, "stop": True})
                check("runtime_object_by_path", False, "game never became ready")
                check("runtime_object_by_path_class", False, "game never became ready")
                check("runtime_object_no_handle", False, "game never became ready")
                check("runtime_stop_action", False, "game never became ready")

            # 3. An exported image must be importable in the same step. The G293
            # art run shipped 10 PNGs with no `.import` sidecar: every sprite was
            # blank while all 12 gameplay checks passed.
            created = engine.tool("canvas.create", {"width": 32, "height": 32, "background": "#ff0000ff"})
            handle = int(created.get("data", {}).get("handle", 0))
            check("canvas_created", handle > 0, created)
            exported = engine.tool("canvas.export", {"handle": handle, "path": "res://probe.png"}, confirm=True)
            exp_data = exported.get("data", {}) if isinstance(exported.get("data"), dict) else {}
            check("canvas_export_saved", bool(exp_data.get("saved")), exported)
            check("canvas_export_imported", bool(exp_data.get("imported")), exp_data)
            check("canvas_export_sidecar", (project / "probe.png.import").exists(), "probe.png.import missing")

            # 4. A dead end must say so. `agent.team` on a project without a
            # team policy used to answer a bare "unsupported"; a real model then
            # retried it and burned its whole output budget thinking about it.
            team = failure_of(engine, "agent.team", {"action": "catalog"})
            team_data = team.get("data", {}) if isinstance(team.get("data"), dict) else {}
            # agent.* tools return their own {ok,code,message,data} envelope, so a
            # dispatcher-wrapped failure nests it one level deeper.
            if "hint" not in team_data and isinstance(team_data.get("data"), dict):
                team_data = team_data["data"]
            check("team_dead_end_has_hint", bool(str(team_data.get("hint", "")).strip()), team)
            check("team_dead_end_hint_chinese", "岗位" in str(team_data.get("hint", "")), team_data)
    finally:
        shutil.rmtree(root, ignore_errors=True)

    print(f"G294_ERGONOMICS_RESULT={'PASS' if not failures else 'FAIL'} "
          f"passed={checks - len(failures)} failed={len(failures)}")
    for item in failures:
        print("  " + item)
    return 0 if not failures else 1


if __name__ == "__main__":
    sys.exit(main())
