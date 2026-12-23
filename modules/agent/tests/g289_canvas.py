#!/usr/bin/env python3
"""G289: the canvas.* tool family on a real engine.

Covers the four semantic tools end to end: create -> layers -> drawing ->
Chinese text -> inspect pixels/preview -> undo/redo -> export PNG.
"""

from __future__ import annotations

import argparse
import base64
import shutil
import struct
import sys
import tempfile
from pathlib import Path
from typing import Any, cast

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


def call(
    engine: V2Engine,
    name: str,
    args: dict[str, Any],
    *,
    dry_run: bool = False,
    confirm: bool = False,
) -> dict[str, Any]:
    params: dict[str, Any] = {"name": name, "arguments": args, "dry_run": dry_run}
    if confirm:
        params["confirm"] = True
    reply = engine.call("tools/call", params)
    if "error" in reply:
        return {"ok": False, "code": "rpc_error", "message": str(reply["error"]), "data": {}}
    return cast(dict[str, Any], reply["result"]["structuredContent"])


def png_size(raw: bytes) -> tuple[int, int]:
    if not raw.startswith(b"\x89PNG\r\n\x1a\n") or len(raw) < 24:
        return 0, 0
    return struct.unpack(">II", raw[16:24])


def alpha_of(pixel: dict[str, Any]) -> float:
    color = pixel.get("color", {})
    rgba = color.get("rgba") or []
    return float(rgba[3]) if len(rgba) == 4 else 0.0


def rgba_of(pixel: dict[str, Any]) -> list[float]:
    return [float(v) for v in (pixel.get("color", {}).get("rgba") or [])]


def pixel_at(engine: V2Engine, handle: int, x: int, y: int) -> dict[str, Any]:
    reply = call(
        engine,
        "canvas.inspect",
        {
            "action": "pixels",
            "handle": handle,
            "region": {"x": x, "y": y, "width": 1, "height": 1},
        },
    )
    pixels = reply.get("data", {}).get("pixels", [])
    return pixels[0] if pixels else {}


def non_transparent(pixels: list[dict[str, Any]]) -> int:
    count = 0
    for pixel in pixels:
        if alpha_of(pixel) > 0:
            count += 1
    return count


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    args = parser.parse_args()

    root = Path(tempfile.mkdtemp(prefix="g289-canvas-"))
    project = root / "project"
    try:
        shutil.copytree(
            REPO / "tests" / "fixtures" / "g76-project", project, ignore=shutil.ignore_patterns(".godot", "*.uid")
        )
        with V2Engine(exe=args.exe, project=project, token="g289canvas", headless=True) as engine:
            listed = engine.call("tools/list", {}).get("result", {}).get("tools", [])
            names = {tool.get("name") for tool in listed}
            check(
                "tools_list_has_canvas",
                {"canvas.create", "canvas.edit", "canvas.inspect", "canvas.export"} <= names,
                sorted(name for name in names if str(name).startswith("canvas.")),
            )
            # Same rule as everywhere else: no pinned surface count, only shape.
            check(
                "tools_list_count",
                bool(listed) and len(names) == len(listed) and all("." in str(n) for n in names),
                len(listed),
            )

            created = call(
                engine,
                "canvas.create",
                {
                    "width": 96,
                    "height": 96,
                    "background": "#00000000",
                },
            )
            handle = created.get("data", {}).get("handle", 0)
            check("create", created.get("ok") is True and isinstance(handle, int) and handle > 0, created)
            check(
                "create_state",
                created.get("data", {}).get("width") == 96 and created.get("data", {}).get("height") == 96,
                created.get("data"),
            )

            state = call(engine, "canvas.inspect", {"action": "state", "handle": handle})
            check("inspect_state", state.get("ok") is True and state.get("data", {}).get("layer_count") == 1, state)
            check("default_layer_name", state.get("data", {}).get("layers", [{}])[0].get("name") == "背景", state)

            layer = call(
                engine,
                "canvas.edit",
                {
                    "action": "add_layer",
                    "handle": handle,
                    "name": "主体",
                    "include_preview": False,
                },
            )
            check("add_layer", layer.get("ok") is True and layer.get("data", {}).get("layer") == 1, layer)

            ellipse = call(
                engine,
                "canvas.edit",
                {
                    "action": "shape",
                    "handle": handle,
                    "shape": "ellipse",
                    "rect": {"x": 16, "y": 16, "width": 64, "height": 64},
                    "color": "#3aa655ff",
                    "fill": True,
                    "stroke_width": 4,
                    "stroke_color": "#143d1fff",
                    "include_preview": True,
                    "max_size": 256,
                },
            )
            preview = ellipse.get("data", {}).get("preview", {})
            width, height = png_size(base64.b64decode(str(preview.get("base64", ""))))
            check("ellipse", ellipse.get("ok") is True and ellipse.get("data", {}).get("applied") is True, ellipse)
            check(
                "ellipse_preview",
                preview.get("mime") == "image/png" and (width, height) == (96, 96),
                [preview.get("mime"), width, height],
            )

            center = call(
                engine,
                "canvas.inspect",
                {
                    "action": "pixels",
                    "handle": handle,
                    "region": {"x": 48, "y": 48, "width": 1, "height": 1},
                },
            )
            center_color = (center.get("data", {}).get("pixels") or [{}])[0].get("color", {})
            check("ellipse_center_green", str(center_color.get("hex", "")).lower().startswith("#3aa655"), center_color)

            text_layer = call(
                engine,
                "canvas.edit",
                {
                    "action": "add_layer",
                    "handle": handle,
                    "name": "文字",
                    "include_preview": False,
                },
            )
            check(
                "add_text_layer",
                text_layer.get("ok") is True and text_layer.get("data", {}).get("layer") == 2,
                text_layer,
            )

            text = call(
                engine,
                "canvas.edit",
                {
                    "action": "text",
                    "handle": handle,
                    "text": "史莱姆",
                    "x": 4,
                    "y": 4,
                    "font_size": 22,
                    "color": "#ffffffff",
                    "include_preview": True,
                    "max_size": 96,
                },
            )
            check("chinese_text", text.get("ok") is True and text.get("data", {}).get("applied") is True, text)

            text_pixels = call(
                engine,
                "canvas.inspect",
                {
                    "action": "pixels",
                    "handle": handle,
                    "region": {"x": 0, "y": 0, "width": 16, "height": 16},
                },
            )
            ink = non_transparent(text_pixels.get("data", {}).get("pixels", []))
            check("chinese_text_has_ink", ink > 10, ink)
            check(
                "chinese_text_ink_reported",
                text.get("data", {}).get("ink_pixels", 0) > 20,
                text.get("data", {}).get("ink_pixels"),
            )

            hidden = call(
                engine,
                "canvas.edit",
                {
                    "action": "set_layer",
                    "handle": handle,
                    "layer": 2,
                    "visible": False,
                    "include_preview": False,
                },
            )
            check("hide_text_layer", hidden.get("ok") is True, hidden)
            hidden_pixels = call(
                engine,
                "canvas.inspect",
                {
                    "action": "pixels",
                    "handle": handle,
                    "region": {"x": 0, "y": 0, "width": 16, "height": 16},
                },
            )
            check(
                "hidden_text_clears_composite",
                non_transparent(hidden_pixels.get("data", {}).get("pixels", [])) == 0,
                non_transparent(hidden_pixels.get("data", {}).get("pixels", [])),
            )

            shown = call(
                engine,
                "canvas.edit",
                {
                    "action": "set_layer",
                    "handle": handle,
                    "layer": 2,
                    "visible": True,
                    "include_preview": False,
                },
            )
            check("show_text_layer", shown.get("ok") is True, shown)

            undone = call(
                engine,
                "canvas.edit",
                {
                    "action": "undo",
                    "handle": handle,
                    "include_preview": False,
                },
            )
            check("undo", undone.get("ok") is True and undone.get("data", {}).get("changed") is True, undone)
            redone = call(
                engine,
                "canvas.edit",
                {
                    "action": "redo",
                    "handle": handle,
                    "include_preview": False,
                },
            )
            check("redo", redone.get("ok") is True and redone.get("data", {}).get("changed") is True, redone)

            history = call(engine, "canvas.inspect", {"action": "history", "handle": handle})
            check(
                "history_labels",
                history.get("ok") is True and len(history.get("data", {}).get("undo_labels", [])) >= 4,
                history,
            )

            exported = call(
                engine,
                "canvas.export",
                {
                    "handle": handle,
                    "path": "res://g289_canvas.png",
                    "overwrite": True,
                },
                confirm=True,
            )
            out_path = project / "g289_canvas.png"
            check(
                "export", exported.get("ok") is True and out_path.exists() and out_path.stat().st_size > 100, exported
            )
            if out_path.exists():
                dims = png_size(out_path.read_bytes())
                check("export_png_size", dims == (96, 96), dims)

            dry_path = project / "g289_dry.png"
            dry = call(
                engine,
                "canvas.export",
                {
                    "handle": handle,
                    "path": "res://g289_dry.png",
                },
                dry_run=True,
            )
            check("export_dry_run", dry.get("ok") is True and not dry_path.exists(), dry)

            missing = call(engine, "canvas.inspect", {"action": "state", "handle": 999999})
            check("bad_handle", missing.get("ok") is False, missing)

            flood_canvas = call(
                engine,
                "canvas.create",
                {
                    "width": 64,
                    "height": 64,
                    "background": "#00000000",
                },
            )
            flood_handle = flood_canvas.get("data", {}).get("handle", 0)
            outline = call(
                engine,
                "canvas.edit",
                {
                    "action": "shape",
                    "handle": flood_handle,
                    "shape": "rect",
                    "rect": {"x": 8, "y": 8, "width": 48, "height": 48},
                    "color": "#ff0000ff",
                    "fill": False,
                    "stroke_width": 4,
                    "include_preview": False,
                },
            )
            check("flood_outline", outline.get("ok") is True, outline)
            flood = call(
                engine,
                "canvas.edit",
                {
                    "action": "flood",
                    "handle": flood_handle,
                    "x": 32,
                    "y": 32,
                    "color": "#0000ffff",
                    "tolerance": 0,
                    "include_preview": False,
                },
            )
            check(
                "flood_applied", flood.get("ok") is True and flood.get("data", {}).get("filled_pixels", 0) > 100, flood
            )
            flood_center = call(
                engine,
                "canvas.inspect",
                {
                    "action": "pixels",
                    "handle": flood_handle,
                    "region": {"x": 32, "y": 32, "width": 1, "height": 1},
                },
            )
            flood_color = (flood_center.get("data", {}).get("pixels") or [{}])[0].get("color", {})
            check("flood_center_blue", str(flood_color.get("hex", "")).lower().startswith("#0000ff"), flood_color)
            outside = call(
                engine,
                "canvas.inspect",
                {
                    "action": "pixels",
                    "handle": flood_handle,
                    "region": {"x": 2, "y": 2, "width": 1, "height": 1},
                },
            )
            outside_alpha = alpha_of((outside.get("data", {}).get("pixels") or [{}])[0])
            check("flood_stays_inside_outline", outside_alpha == 0, outside_alpha)
            flood_undo = call(
                engine,
                "canvas.edit",
                {
                    "action": "undo",
                    "handle": flood_handle,
                    "include_preview": False,
                },
            )
            undone_center = call(
                engine,
                "canvas.inspect",
                {
                    "action": "pixels",
                    "handle": flood_handle,
                    "region": {"x": 32, "y": 32, "width": 1, "height": 1},
                },
            )
            undone_alpha = alpha_of((undone_center.get("data", {}).get("pixels") or [{}])[0])
            check("flood_undo", flood_undo.get("ok") is True and undone_alpha == 0, undone_alpha)

            wrong = call(engine, "canvas.edit", {"action": "not_an_action", "handle": handle})
            check("bad_action", wrong.get("ok") is False, wrong)

            layers = call(
                engine,
                "canvas.create",
                {
                    "width": 48,
                    "height": 48,
                    "background": "#00000000",
                },
            )
            layers_handle = layers.get("data", {}).get("handle", 0)
            add_a = call(
                engine,
                "canvas.edit",
                {
                    "action": "add_layer",
                    "handle": layers_handle,
                    "name": "A",
                    "color": "#ff0000ff",
                    "include_preview": False,
                },
            )
            add_b = call(
                engine,
                "canvas.edit",
                {
                    "action": "add_layer",
                    "handle": layers_handle,
                    "name": "B",
                    "color": "#0000ffff",
                    "opacity": 50,
                    "include_preview": False,
                },
            )
            check("layer_stack", add_a.get("ok") is True and add_b.get("ok") is True, [add_a, add_b])
            blend_rgba = rgba_of(pixel_at(engine, layers_handle, 24, 24))
            check(
                "layer_opacity_blend",
                len(blend_rgba) == 4
                and 0.35 < blend_rgba[0] < 0.65
                and blend_rgba[1] < 0.15
                and 0.35 < blend_rgba[2] < 0.65,
                blend_rgba,
            )

            duplicate = call(
                engine,
                "canvas.edit",
                {
                    "action": "duplicate_layer",
                    "handle": layers_handle,
                    "layer": 2,
                    "include_preview": False,
                },
            )
            dup_state = call(engine, "canvas.inspect", {"action": "state", "handle": layers_handle})
            check(
                "duplicate_layer",
                duplicate.get("ok") is True and dup_state.get("data", {}).get("layer_count") == 4,
                duplicate,
            )

            moved = call(
                engine,
                "canvas.edit",
                {
                    "action": "move_layer",
                    "handle": layers_handle,
                    "layer": 3,
                    "to": 1,
                    "include_preview": False,
                },
            )
            check("move_layer", moved.get("ok") is True, moved)

            updated = call(
                engine,
                "canvas.edit",
                {
                    "action": "set_layer",
                    "handle": layers_handle,
                    "layer": 1,
                    "name": "B2",
                    "opacity": 100,
                    "blend": "normal",
                    "visible": True,
                    "include_preview": False,
                },
            )
            check("set_layer", updated.get("ok") is True, updated)
            stacked = call(engine, "canvas.inspect", {"action": "state", "handle": layers_handle})
            layer_names = [item.get("name") for item in stacked.get("data", {}).get("layers", [])]
            check("set_layer_readback", "B2" in layer_names, layer_names)

            merged = call(
                engine,
                "canvas.edit",
                {
                    "action": "merge_layer",
                    "handle": layers_handle,
                    "layer": 1,
                    "include_preview": False,
                },
            )
            merged_state = call(engine, "canvas.inspect", {"action": "state", "handle": layers_handle})
            check(
                "merge_layer", merged.get("ok") is True and merged_state.get("data", {}).get("layer_count") == 3, merged
            )

            removed = call(
                engine,
                "canvas.edit",
                {
                    "action": "remove_layer",
                    "handle": layers_handle,
                    "layer": 1,
                    "include_preview": False,
                },
            )
            removed_state = call(engine, "canvas.inspect", {"action": "state", "handle": layers_handle})
            check(
                "remove_layer",
                removed.get("ok") is True and removed_state.get("data", {}).get("layer_count") == 2,
                removed,
            )

            source = call(
                engine,
                "image.mutate",
                {
                    "action": "create",
                    "width": 8,
                    "height": 8,
                    "color": "#ff00ffff",
                },
            )
            source_handle = source.get("data", {}).get("handle", 0)
            stamp_canvas = call(
                engine,
                "canvas.create",
                {
                    "width": 32,
                    "height": 32,
                    "background": "#00000000",
                },
            )
            stamp_handle = stamp_canvas.get("data", {}).get("handle", 0)
            stamped = call(
                engine,
                "canvas.edit",
                {
                    "action": "stamp",
                    "handle": stamp_handle,
                    "source_handle": source_handle,
                    "x": 8,
                    "y": 8,
                    "scale": 200,
                    "include_preview": False,
                },
            )
            stamp_pixel = pixel_at(engine, stamp_handle, 12, 12)
            check(
                "stamp_handle",
                stamped.get("ok") is True
                and str(stamp_pixel.get("color", {}).get("hex", "")).lower().startswith("#ff00ff"),
                stamped,
            )

            rotated = call(
                engine,
                "canvas.create",
                {
                    "width": 32,
                    "height": 16,
                    "background": "#112233ff",
                },
            )
            rotated_handle = rotated.get("data", {}).get("handle", 0)
            rotated_edit = call(
                engine,
                "canvas.edit",
                {
                    "action": "rotate",
                    "handle": rotated_handle,
                    "turn": 90,
                    "include_preview": False,
                },
            )
            check(
                "rotate_dims",
                rotated_edit.get("ok") is True
                and rotated_edit.get("data", {}).get("width") == 16
                and rotated_edit.get("data", {}).get("height") == 32,
                rotated_edit,
            )

            resized = call(
                engine,
                "canvas.edit",
                {
                    "action": "resize",
                    "handle": rotated_handle,
                    "width": 64,
                    "height": 48,
                    "anchor": "center",
                    "include_preview": False,
                },
            )
            check(
                "resize_dims",
                resized.get("ok") is True
                and resized.get("data", {}).get("width") == 64
                and resized.get("data", {}).get("height") == 48,
                resized,
            )

            cropped = call(
                engine,
                "canvas.edit",
                {
                    "action": "crop",
                    "handle": rotated_handle,
                    "rect": {"x": 8, "y": 8, "width": 20, "height": 16},
                    "include_preview": False,
                },
            )
            check(
                "crop_dims",
                cropped.get("ok") is True
                and cropped.get("data", {}).get("width") == 20
                and cropped.get("data", {}).get("height") == 16,
                cropped,
            )

            flipped = call(
                engine,
                "canvas.edit",
                {
                    "action": "flip",
                    "handle": rotated_handle,
                    "axis": "xy",
                    "include_preview": False,
                },
            )
            check("flip", flipped.get("ok") is True, flipped)

            jpg = call(
                engine,
                "canvas.export",
                {
                    "handle": rotated_handle,
                    "path": "res://g289_canvas.jpg",
                    "quality": 80,
                    "overwrite": True,
                },
                confirm=True,
            )
            webp = call(
                engine,
                "canvas.export",
                {
                    "handle": rotated_handle,
                    "path": "res://g289_canvas.webp",
                    "quality": 80,
                    "overwrite": True,
                },
                confirm=True,
            )
            check(
                "export_jpg_webp",
                jpg.get("ok") is True
                and webp.get("ok") is True
                and (project / "g289_canvas.jpg").exists()
                and (project / "g289_canvas.webp").exists(),
                [jpg, webp],
            )
    finally:
        shutil.rmtree(root, ignore_errors=True)

    print(f"G289_RESULT={'PASS' if FAILED == 0 else 'FAIL'} passed={PASSED} failed={FAILED}")
    return 0 if FAILED == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
