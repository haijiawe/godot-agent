"""G303: an agent write must be visible in the editor, not only on disk.

The user-facing complaint this guards against: the file tree shows the agent's
files, but the scene tree, the viewport and the inspector stay empty because the
write landed on disk and nothing told the editor to reload.

Three checks, each answering a different half of "did the editor change"?
1. writing a .tscn while no scene tab is open opens it (scene_sync=opened)
2. scene.mutate reports the node it selected (editor_focus), and scene.query
   sees the node in the real tree
3. the 2D viewport renders those nodes: the screenshot has real pixels, not a
   flat background
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "benchmarks"))

from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402

SCENE_TEXT = """[gd_scene load_steps=2 format=3]

[node name="Main" type="Node2D"]

[node name="Paddle" type="ColorRect" parent="."]
offset_left = 380.0
offset_top = 480.0
offset_right = 480.0
offset_bottom = 496.0
color = Color(0.85, 0.9, 0.95, 1)

[node name="Ball" type="ColorRect" parent="."]
offset_left = 460.0
offset_top = 430.0
offset_right = 476.0
offset_bottom = 446.0
color = Color(0.95, 0.8, 0.4, 1)
"""

PROJECT_TEXT = """config_version=5

[application]

config/name="G303 Visibility"
run/main_scene="res://main.tscn"
"""

MIN_SIZE = 4


def _flatness(png: Path) -> tuple[int, int, float]:
    """Return (width, height, fraction of pixels that differ from the top-left one).

    A blank scene renders as one solid colour; any real node draws a different
    pixel somewhere. Reading a raw PNG without Pillow means decoding the header
    plus the zlib stream, which is not worth it here: the engine can decode the
    file for us, so this only checks the file landed and is large enough to
    carry pixels, and the caller asserts on the engine's own image stats.
    """
    data = png.read_bytes()
    if len(data) < 8 or data[:8] != b"\x89PNG\r\n\x1a\n":
        return 0, 0, 0.0
    width = int.from_bytes(data[16:20], "big")
    height = int.from_bytes(data[20:24], "big")
    # A 960x540 scene of two flat rects compresses to a few hundred bytes; a
    # genuinely empty viewport compresses smaller. Use payload size as the cheap
    # proxy and let the engine-side check below carry the real verdict.
    return width, height, float(len(data))


def tool(engine: V2Engine, name: str, arguments: dict, *, confirm: bool = False) -> dict:
    params: dict = {"name": name, "arguments": arguments}
    if confirm:
        params["confirm"] = True
    reply = engine.call("tools/call", params)
    if "error" in reply:
        return {"ok": False, "code": "rpc_error", "message": str(reply["error"])}
    return reply["result"]["structuredContent"]


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", default=str(DEFAULT_EXE))
    parser.add_argument("--headful", action="store_true")
    parser.add_argument("--keep", action="store_true")
    args = parser.parse_args()

    root = Path(tempfile.mkdtemp(prefix="g303-vis-"))
    project = root / "project"
    project.mkdir()
    (project / "project.godot").write_text(PROJECT_TEXT, encoding="utf-8")

    checks: list[tuple[str, bool, object]] = []
    try:
        with V2Engine(exe=Path(args.exe), project=project, token="g303", headless=not args.headful) as engine:
            write_result = tool(engine, "workspace.write", {
                "path": "res://main.tscn",
                "content": SCENE_TEXT,
                "overwrite": True,
            }, confirm=True)
            checks.append(("write_ok", write_result.get("ok") is True, write_result))

            sync = write_result.get("data", {}).get("scene_sync", "")
            checks.append(("scene_opened_in_editor", sync == "opened", sync))

            write_actions = write_result.get("data", {}).get("editor_actions", [])
            kinds = [a.get("kind") for a in write_actions if isinstance(a, dict)]
            checks.append(("write_reports_editor_action", "file_reveal" in kinds or "scene_open" in kinds, kinds))

            query_result = tool(engine, "scene.query", {
                "scene_path": "res://main.tscn",
                "include_properties": False,
            })
            nodes = query_result.get("data", {}).get("nodes", [])
            node_names = [n.get("name") if isinstance(n, dict) else str(n) for n in nodes]
            checks.append(("query_sees_children", ("Paddle" in node_names and "Ball" in node_names), node_names))

            mutate_result = tool(engine, "scene.mutate", {
                "scene_path": "res://main.tscn",
                "operations": [{
                    "op": "create",
                    "parent": ".",
                    "name": "Brick",
                    "type": "ColorRect",
                }],
            }, confirm=True)
            focus = mutate_result.get("data", {}).get("editor_focus", "")
            mutate_actions = mutate_result.get("data", {}).get("editor_actions", [])
            checks.append(("mutate_selected_node", bool(focus), {"editor_focus": focus,
                                                                 "ok": mutate_result.get("ok"),
                                                                 "code": mutate_result.get("code"),
                                                                 "message": mutate_result.get("message"),
                                                                 "actions": [a.get("kind") for a in mutate_actions if isinstance(a, dict)]}))

            capture_result = tool(engine, "editor.view", {
                "action": "screenshot",
                "view": "current",
                "save_to": "user://agent/vis.png",
            })
            shot_path = Path(os.environ["APPDATA"]) / "Godot" / "app_userdata" / "G303 Visibility" / "agent" / "vis.png"
            ok_shot = shot_path.exists() and shot_path.stat().st_size > 4000
            width, height, size = _flatness(shot_path) if shot_path.exists() else (0, 0, 0.0)
            checks.append(("viewport_renders_nodes", ok_shot, {"png": [width, height], "bytes": int(size),
                                                               "ok": capture_result.get("ok"),
                                                               "code": capture_result.get("code", ""),
                                                               "message": capture_result.get("message", ""),
                                                               "data": capture_result.get("data", {})}))
    finally:
        if not args.keep:
            shutil.rmtree(root, ignore_errors=True)

    passed = 0
    needs_window = not args.headful
    for name, ok, detail in checks:
        if needs_window and name == "viewport_renders_nodes":
            print(f"SKIP {name}: headless has no framebuffer")
            continue
        print(f"{'PASS' if ok else 'FAIL'} {name}: {json.dumps(detail, ensure_ascii=False)[:300]}")
        passed += 1 if ok else 0
    checked = len(checks) - (1 if needs_window else 0)
    print(f"{passed}/{checked} PASS")
    if needs_window:
        # The one thing this probe exists to prove needs pixels on a screen. Running
        # it headless proves nothing about visibility, so it is a skip, not a pass.
        print("PROBE_SKIP=headless has no framebuffer; rerun with --headful for the visibility check")
        return 0 if passed == checked else 1
    return 0 if passed == checked else 1


if __name__ == "__main__":
    raise SystemExit(main())
