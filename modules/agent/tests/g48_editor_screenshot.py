"""G48 editor.view screenshot: headless refusal and windowed PNG capture."""
from __future__ import annotations

import argparse
import shutil
import sys
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "benchmarks"))
from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
parser.add_argument("--headful", action="store_true", help="run with a real window and expect PNG output")
args = parser.parse_args()

passed = 0
failed = 0


def check(name: str, condition: bool, detail: str = "") -> None:
    global passed, failed
    if condition:
        passed += 1
        print(f"PASS {name}")
    else:
        failed += 1
        print(f"FAIL {name} {detail}")


root = Path(tempfile.mkdtemp(prefix="g48-editor-shot-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g20-project", project)
    with V2Engine(exe=args.exe, project=project, token="g48", headless=not args.headful) as engine:
        names = {tool["name"] for tool in engine.call("tools/list", {})["result"]["tools"]}
        check("tool count is at least 59", len(names) >= 59, len(names))
        check("editor.view lists screenshot action", "editor.view" in names, sorted(names))

        dry = engine.tool(
            "editor.view",
            {"action": "screenshot", "space": "3d", "view": "top", "save_to": "user://agent/shots/g48.png"},
            dry_run=True,
        )["data"]
        check("screenshot dry-run plans", dry.get("would_capture") is True, str(dry))
        check("screenshot dry-run keeps logical path", dry.get("path") == "user://agent/shots/g48.png", str(dry))
        check("screenshot dry-run reports space", dry.get("space") == "3d", str(dry))

        bad = engine.call(
            "tools/call",
            {"name": "editor.view", "arguments": {"action": "screenshot", "space": "2d", "view": "top"}},
        )
        structured = bad.get("result", {}).get("structuredContent", {})
        check("2D fixed view is rejected", bool(structured.get("ok") is False), str(bad))
        check("2D fixed view error is invalid_params", structured.get("code") == "invalid_params", str(structured))

        missing = engine.call(
            "tools/call",
            {"name": "editor.view", "arguments": {"action": "screenshot", "space": "3d", "save_to": "res://shot.jpg"}},
        )
        structured = missing.get("result", {}).get("structuredContent", {})
        check("non-PNG save_to is rejected", structured.get("code") == "invalid_params", str(structured))

        outside = engine.call(
            "tools/call",
            {"name": "editor.view", "arguments": {"action": "screenshot", "space": "3d", "save_to": "res://shot.png"}},
        )
        structured = outside.get("result", {}).get("structuredContent", {})
        check("res:// save_to is rejected", structured.get("code") == "invalid_params", str(structured))
        check("res:// save_to points at user://agent", "user://agent/" in str(structured), str(structured))

        if not args.headful:
            reply = engine.call(
                "tools/call",
                {"name": "editor.view", "arguments": {"action": "screenshot", "space": "3d", "view": "current"}},
            )
            structured = reply.get("result", {}).get("structuredContent", {})
            check("headless screenshot fails", structured.get("ok") is False, str(structured))
            check("headless screenshot reason is no_render_output", structured.get("data", {}).get("reason") == "no_render_output", str(structured))
        else:
            shot = engine.tool(
                "editor.view",
                {"action": "screenshot", "space": "3d", "view": "current", "save_to": "user://agent/shots/g48-3d.png"},
            )["data"]
            absolute = Path(shot.get("absolute_path", ""))
            check("3D screenshot ok", shot.get("width", 0) > 0 and shot.get("height", 0) > 0, str(shot))
            check("3D screenshot wrote bytes", shot.get("bytes", 0) > 100, str(shot))
            check("3D screenshot file exists", absolute.is_file(), str(shot))
            check("3D screenshot is not camera_restored", shot.get("camera_restored") is False, str(shot))
            check("default screenshot omits base64", "base64" not in shot, str(shot))

            image_shot = engine.tool(
                "editor.view",
                {
                    "action": "screenshot",
                    "space": "3d",
                    "view": "current",
                    "save_to": "user://agent/shots/g48-image.png",
                    "include_image": True,
                },
            )["data"]
            check("include_image adds PNG mime", image_shot.get("mime") == "image/png", str(image_shot))
            check(
                "include_image adds PNG base64",
                str(image_shot.get("base64", "")).startswith("iVBOR"),
                str(image_shot)[:200],
            )

            before = engine.tool("editor.view", {"action": "state"})["data"].get("camera", {})
            top = engine.tool(
                "editor.view",
                {"action": "screenshot", "space": "3d", "view": "top", "save_to": "user://agent/shots/g48-top.png"},
            )["data"]
            after = engine.tool("editor.view", {"action": "state"})["data"].get("camera", {})
            check("top screenshot ok", Path(top.get("absolute_path", "")).is_file(), str(top))
            check("top screenshot restored camera", top.get("camera_restored") is True, str(top))
            check("camera position restored", before.get("position") == after.get("position"), f"{before} -> {after}")
            check("camera rotation restored", before.get("x_rotation") == after.get("x_rotation") and before.get("y_rotation") == after.get("y_rotation"), f"{before} -> {after}")

            shot2d = engine.tool(
                "editor.view",
                {"action": "screenshot", "space": "2d", "view": "current", "save_to": "user://agent/shots/g48-2d.png"},
            )["data"]
            check("2D screenshot ok", Path(shot2d.get("absolute_path", "")).is_file(), str(shot2d))
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"G48_RESULT passed={passed} failed={failed}")
sys.exit(1 if failed else 0)
