#!/usr/bin/env python3
"""G288: image.mutate acts as a small drawing canvas.

Pins the minimum human-like loop on the real engine:
create -> shape -> stroke -> preview -> undo/redo -> save.

The preview must be a real PNG base64 payload (the LLM vision path reads
data.preview.base64), and undo must restore the exact previous pixels.
"""

from __future__ import annotations

import argparse
import base64
import shutil
import struct
import sys
import tempfile
from pathlib import Path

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


def call(engine: V2Engine, name: str, args: dict, *, dry_run: bool = False, confirm: bool = False) -> dict:
    params = {"name": name, "arguments": args, "dry_run": dry_run}
    if confirm:
        params["confirm"] = True
    reply = engine.call("tools/call", params)
    if "error" in reply:
        return {"ok": False, "code": "rpc_error", "message": str(reply["error"]), "data": {}}
    return reply["result"]["structuredContent"]


def png_size(encoded: str) -> tuple[int, int]:
    raw = base64.b64decode(encoded)
    if not raw.startswith(b"\x89PNG\r\n\x1a\n") or len(raw) < 24:
        return 0, 0
    return struct.unpack(">II", raw[16:24])


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    args = parser.parse_args()

    root = Path(tempfile.mkdtemp(prefix="g288-canvas-"))
    project = root / "project"
    try:
        shutil.copytree(REPO / "tests" / "fixtures" / "g76-project", project,
                        ignore=shutil.ignore_patterns(".godot", "*.uid"))
        with V2Engine(exe=args.exe, project=project, token="g288canvas", headless=True) as engine:
            created = call(engine, "image.mutate", {
                "action": "create", "width": 128, "height": 128, "color": "#00000000",
            })
            handle = created.get("data", {}).get("handle", 0)
            check("create", created.get("ok") is True and isinstance(handle, int) and handle > 0, created)

            shape = call(engine, "image.mutate", {
                "action": "shape", "handle": handle, "shape": "rect",
                "rect": {"x": 16, "y": 16, "width": 96, "height": 96},
                "color": "#3aa655ff", "fill": True, "stroke_width": 4,
                "stroke_color": "#143d1fff", "include_preview": True, "max_size": 256,
            })
            preview = shape.get("data", {}).get("preview", {})
            width, height = png_size(str(preview.get("base64", "")))
            check("shape", shape.get("ok") is True and shape.get("data", {}).get("applied") is True, shape)
            check("shape_preview_png", preview.get("mime") == "image/png" and (width, height) == (128, 128),
                  [preview.get("mime"), width, height])
            check("shape_undo_depth", shape.get("data", {}).get("undo_depth") == 1, shape)

            center = call(engine, "image.mutate", {
                "action": "get", "handle": handle,
                "region": {"x": 64, "y": 64, "width": 1, "height": 1},
            })
            center_pixel = (center.get("data", {}).get("pixels") or [{}])[0]
            check("shape_center_green", str(center_pixel.get("color", {}).get("hex", "")).lower().startswith("#3aa655"),
                  center_pixel)

            stroke = call(engine, "image.mutate", {
                "action": "stroke", "handle": handle,
                "points": [[24, 100], [40, 80], [56, 100], [72, 80], [88, 100]],
                "color": "#ffcc00ff", "thickness": 5, "include_preview": True, "max_size": 256,
            })
            check("stroke", stroke.get("ok") is True and stroke.get("data", {}).get("undo_depth") == 2, stroke)
            stroke_pixel = call(engine, "image.mutate", {
                "action": "get", "handle": handle,
                "region": {"x": 40, "y": 80, "width": 1, "height": 1},
            })
            stroke_color = (stroke_pixel.get("data", {}).get("pixels") or [{}])[0].get("color", {}).get("hex", "")
            check("stroke_pixel_yellow", str(stroke_color).lower().startswith("#ffcc00"), stroke_color)

            undone = call(engine, "image.mutate", {
                "action": "undo", "handle": handle, "include_preview": True, "max_size": 128,
            })
            undone_pixel = call(engine, "image.mutate", {
                "action": "get", "handle": handle,
                "region": {"x": 40, "y": 80, "width": 1, "height": 1},
            })
            undone_color = (undone_pixel.get("data", {}).get("pixels") or [{}])[0].get("color", {}).get("hex", "")
            check("undo", undone.get("ok") is True and undone.get("data", {}).get("undo_depth") == 1, undone)
            check("undo_restores_green", str(undone_color).lower().startswith("#3aa655"), undone_color)

            redone = call(engine, "image.mutate", {
                "action": "redo", "handle": handle, "include_preview": True, "max_size": 128,
            })
            redone_pixel = call(engine, "image.mutate", {
                "action": "get", "handle": handle,
                "region": {"x": 40, "y": 80, "width": 1, "height": 1},
            })
            redone_color = (redone_pixel.get("data", {}).get("pixels") or [{}])[0].get("color", {}).get("hex", "")
            check("redo", redone.get("ok") is True and redone.get("data", {}).get("redo_depth") == 0, redone)
            check("redo_restores_yellow", str(redone_color).lower().startswith("#ffcc00"), redone_color)

            dry = call(engine, "image.mutate", {
                "action": "stroke", "handle": handle, "points": [[0, 0], [127, 127]],
                "color": "#ff0000ff", "thickness": 8,
            }, dry_run=True)
            check("dry_run_plans", dry.get("ok") is True and dry.get("data", {}).get("would_draw") is True, dry)
            dry_pixel = call(engine, "image.mutate", {
                "action": "get", "handle": handle,
                "region": {"x": 0, "y": 0, "width": 1, "height": 1},
            })
            dry_color = (dry_pixel.get("data", {}).get("pixels") or [{}])[0].get("color", {}).get("hex", "")
            check("dry_run_not_applied", not str(dry_color).lower().startswith("#ff0000"), dry_color)

            saved = call(engine, "image.mutate", {
                "action": "save", "handle": handle, "path": "res://g288_canvas.png",
                "overwrite": True,
            }, confirm=True)
            check("save", saved.get("ok") is True and (project / "g288_canvas.png").exists(), saved)

            missing = call(engine, "image.mutate", {
                "action": "preview", "handle": 999999,
            })
            check("bad_handle", missing.get("ok") is False, missing)
    finally:
        shutil.rmtree(root, ignore_errors=True)

    print(f"G288_RESULT={'PASS' if FAILED == 0 else 'FAIL'} passed={PASSED} failed={FAILED}")
    return 0 if FAILED == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
