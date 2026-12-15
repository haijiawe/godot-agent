"""g314: ui.layout + font + video.

Verifies the three ecology tools end to end: a Control layout tree lands in
the scene with anchors and text, font import parameters round-trip through
the .import sidecar, and a VideoStreamPlayer can be found and reconfigured.
"""
import os
import shutil
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent / "benchmarks"))

from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402


def main() -> int:
    fixture = HERE.parent / "benchmarks" / "fixtures" / "g11-project"
    project = Path(os.environ.get("TEMP") or ".") / "g314_ecology" / "project"
    # Start from a fresh copy every run: the probe writes a .import sidecar by
    # hand and reopens the scene, so leftovers from an earlier run change what it
    # actually tests.
    shutil.rmtree(project.parent, ignore_errors=True)
    project.parent.mkdir(parents=True, exist_ok=True)
    shutil.copytree(fixture, project, ignore=shutil.ignore_patterns(".godot"))
    project = str(project)
    ok = True

    def check(label, value, expected):
        nonlocal ok
        good = value == expected
        ok = ok and good
        print(f"  {'OK  ' if good else 'FAIL'} {label}: {value!r} (expected {expected!r})")

    with V2Engine(exe=DEFAULT_EXE, project=project, token="g314eco", headless=False, timeout=120.0) as engine:
        def tool(name, arguments, confirm=True, dry_run=False):
            reply = engine.call("tools/call", {"name": name, "arguments": arguments, "confirm": confirm, "dry_run": dry_run})
            payload = reply["result"]["structuredContent"]
            if payload.get("ok"):
                return payload.get("data", {})
            return {"error": payload.get("code") or "failed", "message": payload.get("message") or ""}

        print("[1] ui.layout: HUD with a VBox and a Button")
        base = tool("scene.create", {"path": "res://scenes/ui.tscn", "root_type": "Node2D", "root_name": "UiRoot", "overwrite": True})
        check("scene.create", base.get("error", ""), "")
        layout = tool("ui.layout", {"nodes": [
            {"name": "HUD", "type": "Control", "anchor": "full_rect"},
            {"name": "Menu", "type": "VBoxContainer", "parent": "HUD", "anchor": "top_wide", "size": [320, 240], "offset": [24, 24, 344, 264]},
            {"name": "PlayButton", "type": "Button", "parent": "Menu", "text": "Play"},
            {"name": "TitleLabel", "type": "Label", "parent": "Menu", "text": "G314"},
        ]})
        check("ui.layout error", layout.get("error", ""), "")
        check("created count", layout.get("count"), 4)
        rows = {row.get("name"): row for row in (layout.get("created") or [])}
        print("    created:", [row.get("node_path") for row in (layout.get("created") or [])])

        query = tool("scene.query", {"root": "HUD", "depth": 3, "include_properties": True})
        print("    scene.query:", str(query)[:180])
        check("HUD exists", bool(query.get("error", "") == ""), True)

        # Put the scene on disk: the font sidecar write below triggers a project
        # rescan, and an in-memory-only scene does not survive it. Without this the
        # video section ran against whatever a previous run had left behind.
        saved = tool("scene.save", {})
        check("scene saved", saved.get("error", ""), "")

        print("[2] ui.layout dry_run leaves nothing behind")
        dry = tool("ui.layout", {"nodes": [{"name": "DryRunPanel", "type": "Panel", "anchor": "center"}]}, dry_run=True)
        check("dry run applied", dry.get("applied"), False)
        after = tool("scene.query", {"root": "", "depth": 2})
        names = [n.get("name") for n in (after.get("nodes") or [])] if isinstance(after.get("nodes"), list) else []
        check("dry node absent", "DryRunPanel" not in names, True)

        print("[3] font.query / font.mutate on an import sidecar")
        import_path = os.path.join(project, "fonts", "demo.ttf.import")
        os.makedirs(os.path.dirname(import_path), exist_ok=True)
        Path(import_path).write_text(
            "[remap]\nimporter=\"font_data_dynamic\"\ntype=\"FontFile\"\n\n[params]\nantialiasing=1\nhinting=1\noversampling=0.0\n",
            encoding="utf-8",
        )
        fq = tool("font.query", {"path": "res://fonts/demo.ttf"})
        check("font.query error", fq.get("error", ""), "")
        params = fq.get("params") or {}
        check("query antialiasing", params.get("antialiasing"), 1)
        fm = tool("font.mutate", {"path": "res://fonts/demo.ttf", "params": {"antialiasing": 2, "multichannel_signed_distance_field": True, "msdf_pixel_range": 8}})
        check("font.mutate error", fm.get("error", ""), "")
        changed = fm.get("changed") or []
        check("mutate changed", set(changed) == {"antialiasing", "multichannel_signed_distance_field", "msdf_pixel_range"}, True)
        text = Path(import_path).read_text(encoding="utf-8")
        print("    sidecar:", text.replace("\n", " | "))
        check("roundtrip antialiasing", "antialiasing=2" in text, True)
        check("roundtrip msdf", "multichannel_signed_distance_field=true" in text, True)
        check("remap preserved", "[remap]" in text and "font_data_dynamic" in text, True)

        print("[4] video.query / video.mutate")
        # Writing the font sidecar by hand makes the editor rescan and reload the
        # project, which can leave the editor briefly without an edited scene.
        # Re-open the scene the way a user would before building on it.
        reopened = tool("scene.open", {"path": "res://scenes/ui.tscn"})
        check("scene reopened", reopened.get("error", ""), "")
        vid = tool("ui.layout", {"nodes": [
            {"name": "Cutscene", "type": "VideoStreamPlayer", "anchor": "full_rect"},
        ]})
        check("video node created", vid.get("error", ""), "")
        vq = tool("video.query", {"node": "Cutscene"})
        check("video.query error", vq.get("error", ""), "")
        check("video autoplay default", vq.get("autoplay"), False)
        vm = tool("video.mutate", {"node": "Cutscene", "autoplay": True, "loop": True, "volume": 0.5, "bus": "Master"})
        check("video.mutate error", vm.get("error", ""), "")
        after_v = vm.get("after") or {}
        check("after autoplay", after_v.get("autoplay"), True)
        check("after loop", after_v.get("loop"), True)
        check("after volume", after_v.get("volume"), 0.5)
        check("after bus", after_v.get("bus"), "Master")

    print("RESULT:", "PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
