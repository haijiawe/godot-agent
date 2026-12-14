#!/usr/bin/env python3
"""G91: MultiMesh resource creation, instance editing, clear and save."""

from __future__ import annotations

import argparse
import shutil
import sys
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "benchmarks"))
from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402


def raw(engine: V2Engine, name: str, args: dict, *, dry_run: bool = False, confirm: bool = False) -> dict:
    params: dict = {"name": name, "arguments": args, "dry_run": dry_run}
    if confirm:
        params["confirm"] = True
    reply = engine.call("tools/call", params)
    if "error" in reply:
        raise RuntimeError(f"{name}: {reply['error']}")
    return reply["result"]["structuredContent"]


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--windowed", action="store_true",
                        help="multi mesh instance storage needs a real rendering server")
    args = parser.parse_args()

    root = Path(tempfile.mkdtemp(prefix="g91-multimesh-"))
    project = root / "project"
    failures: list[str] = []
    skipped: list[str] = []
    checks = 0

    def check(name: str, condition: bool, detail: object = "") -> None:
        nonlocal checks
        checks += 1
        if not condition:
            failures.append(f"{name}: {detail}")

    def skip(name: str) -> None:
        skipped.append(name)

    try:
        shutil.copytree(REPO / "tests" / "fixtures" / "g91-project", project,
                        ignore=shutil.ignore_patterns(".godot", "*.uid"))

        with V2Engine(exe=args.exe, project=project, token="g91mesh",
                      headless=not args.windowed) as engine:
            print(f"EDITOR_LOG={engine.log_path}")
            tools = engine.call("tools/list", {})["result"]["tools"]
            check("tool surface is shaped", len(tools) > 0
          and len({item["name"] for item in tools}) == len(tools)
          and all("." in item["name"] for item in tools), len(tools))
            check("multimesh.mutate is visible", any(item["name"] == "multimesh.mutate" for item in tools))

            create_args = {
                "action": "create", "mesh_path": "res://box_mesh.tres",
                "instance_count": 4, "transform_format": "3d",
                "use_colors": True, "use_custom_data": True,
            }
            dry_create = raw(engine, "multimesh.mutate", create_args, dry_run=True)
            check("create dry run predicts mesh and count",
                  dry_create.get("ok") and dry_create["data"]["would_create"] is True
                  and dry_create["data"]["mesh_path"] == "res://box_mesh.tres"
                  and dry_create["data"]["instance_count"] == 4, dry_create)
            created = engine.tool("multimesh.mutate", create_args)
            data = created["data"]
            handle = int(data["handle"])
            check("create returns a handle", handle > 0, data)
            check("create sets instance count", data["instance_count"] == 4, data)
            check("create records mesh", data["mesh_path"] == "res://box_mesh.tres", data)
            check("create records format", data["transform_format"] == "3d", data)
            check("create records color flags", data["use_colors"] is True and data["use_custom_data"] is True, data)

            got = engine.tool("multimesh.mutate", {
                "action": "get", "handle": handle, "include_instances": True, "instance_limit": 4,
            })["data"]
            check("get returns four instances", len(got["instances"]) == 4, got)
            check("default instance transform is identity",
                  got["instances"][0]["transform"]["origin"] == [0.0, 0.0, 0.0], got["instances"][0])

            set_args = {
                "action": "instances_set", "handle": handle, "instances": [
                    {"index": 0, "transform": {"position": [1, 0, 0]}},
                    {"index": 1, "transform": {"basis": [1, 0, 0, 0, 1, 0, 0, 0, 1], "origin": [0, 2, 0]},
                     "color": [1, 0, 0, 1], "custom_data": [0, 0, 1, 0.5]},
                ],
            }
            dry = raw(engine, "multimesh.mutate", set_args, dry_run=True)
            check("instances_set dry run validates", dry.get("ok") and dry["data"]["would_set"] is True, dry)
            applied = engine.tool("multimesh.mutate", set_args)
            check("instances_set writes two edits", applied["data"]["applied"] is True and applied["data"]["count"] == 2, applied)
            preview = applied["data"]["instances"]
            if args.windowed:
                check("instance 0 position reads back", preview[0]["transform"]["origin"] == [1.0, 0.0, 0.0], preview[0])
                check("instance 1 position reads back", preview[1]["transform"]["origin"] == [0.0, 2.0, 0.0], preview[1])
                check("instance 1 color reads back", preview[1]["color"] == [1.0, 0.0, 0.0, 1.0], preview[1])
                check("instance 1 custom data reads back", preview[1]["custom_data"] == [0.0, 0.0, 1.0, 0.5], preview[1])
            else:
                check("instances_set previews two edits",
                      len(preview) >= 2 and preview[0]["index"] == 0 and preview[1]["index"] == 1, preview)
                for name in ("instance 0 position reads back", "instance 1 position reads back",
                             "instance 1 color reads back", "instance 1 custom data reads back"):
                    skip(f"{name} (headless dummy renderer does not store instance data)")

            bad_index = raw(engine, "multimesh.mutate", {
                "action": "instances_set", "handle": handle,
                "instances": [{"index": 4, "transform": {"position": [0, 0, 0]}}],
            })
            check("out-of-range instance is rejected", bad_index.get("code") == "invalid_params", bad_index)

            visible = engine.tool("multimesh.mutate", {
                "action": "set", "handle": handle, "visible_instance_count": 2,
            })["data"]
            check("visible count is set", visible["after"]["visible_instance_count"] == 2, visible)

            shrunk = engine.tool("multimesh.mutate", {
                "action": "set", "handle": handle, "instance_count": 2,
            })["data"]
            check("instance count shrinks", shrunk["after"]["instance_count"] == 2, shrunk)
            check("shrink resets visible count", shrunk["after"]["visible_instance_count"] == -1, shrunk)

            guarded = raw(engine, "multimesh.mutate", {
                "action": "set", "handle": handle, "transform_format": "2d",
            })
            check("format change on a populated multimesh is rejected",
                  guarded.get("code") == "precondition_failed", guarded)

            switched = engine.tool("multimesh.mutate", {
                "action": "set", "handle": handle, "instance_count": 0, "transform_format": "2d",
            })["data"]
            check("count can be emptied and format switched atomically",
                  switched["after"]["instance_count"] == 0 and switched["after"]["transform_format"] == "2d", switched)
            refilled = engine.tool("multimesh.mutate", {
                "action": "set", "handle": handle, "instance_count": 2,
            })["data"]
            check("instance count refills", refilled["after"]["instance_count"] == 2, refilled)
            two_d = engine.tool("multimesh.mutate", {
                "action": "instances_set", "handle": handle,
                "instances": [{"index": 0, "transform": [1, 0, 0, 1, 2, 3]}],
            })["data"]
            if args.windowed:
                check("2d transform writes", two_d["instances"][0]["transform"]["origin"] == [2.0, 3.0], two_d["instances"][0])
            else:
                check("2d transform preview is well formed", "transform" in two_d["instances"][0], two_d["instances"][0])
                skip("2d transform origin readback (headless dummy renderer does not store instance data)")

            no_confirm = raw(engine, "multimesh.mutate", {"action": "clear", "handle": handle})
            check("clear needs confirmation", no_confirm.get("code") == "confirmation_required", no_confirm)
            cleared = engine.tool("multimesh.mutate", {"action": "clear", "handle": handle}, confirm=True)["data"]
            check("clear empties the multimesh", cleared["instance_count"] == 0, cleared)

            save_args = {"action": "save", "handle": handle, "path": "res://out.tres"}
            save_dry = raw(engine, "multimesh.mutate", save_args, dry_run=True)
            check("save dry run", save_dry.get("ok") and save_dry["data"]["would_save"] is True, save_dry)
            save_denied = raw(engine, "multimesh.mutate", save_args)
            check("save needs confirmation", save_denied.get("code") == "confirmation_required", save_denied)
            saved = engine.tool("multimesh.mutate", save_args, confirm=True)["data"]
            check("save writes the resource", saved["saved"] is True and saved["bytes"] > 0, saved)
            check("saved file exists", (project / "out.tres").exists())

            loaded = engine.tool("multimesh.mutate", {"action": "load", "path": "res://out.tres"})["data"]
            check("load reads the saved multimesh", loaded["instance_count"] == 0 and loaded["transform_format"] == "2d", loaded)
            loaded_get = engine.tool("multimesh.mutate", {"action": "get", "path": "res://out.tres"})["data"]
            check("get by path works", loaded_get["mesh_path"] == "res://box_mesh.tres", loaded_get)

            bad_ext = raw(engine, "multimesh.mutate", {"action": "save", "handle": handle, "path": "res://out.xyz"})
            check("unsupported save extension is rejected", bad_ext.get("code") == "invalid_params", bad_ext)

            both = raw(engine, "multimesh.mutate", {
                "action": "create", "mesh_path": "res://box_mesh.tres", "mesh_handle": 1, "instance_count": 1,
            })
            check("two mesh sources are rejected", both.get("code") == "invalid_params", both)

            missing = raw(engine, "multimesh.mutate", {"action": "get", "handle": 999999})
            check("unknown handle is rejected", missing.get("code") == "not_found", missing)
    finally:
        shutil.rmtree(root, ignore_errors=True)

    print(f"G91 multimesh checks={checks} failures={len(failures)} skipped={len(skipped)}")
    for item in skipped:
        print(f"SKIP {item}")
    for failure in failures:
        print(f"FAIL {failure}")
    return 0 if not failures else 1


if __name__ == "__main__":
    raise SystemExit(main())
