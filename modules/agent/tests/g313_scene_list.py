"""g313: scene.list inventory.

Builds a tiny project with two scenes and verifies the agent can enumerate
project scenes and see which one is the main scene and which is open.
"""
import os
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent / "benchmarks"))

from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402


def main() -> int:
    project_dir = Path(os.path.join(os.environ.get("TEMP") or ".", "g313_scene_list", "project"))
    # A folder without project.godot is not a project: the editor keeps the
    # directory it last opened, starts without an EditorNode and every preview
    # capture lands on a null editor (that used to crash the process). Build the
    # fixture explicitly and start from an empty scenes/ so count==2 means two.
    project_dir.mkdir(parents=True, exist_ok=True)
    scenes_dir = project_dir / "scenes"
    if scenes_dir.is_dir():
        for stale in scenes_dir.glob("*.tscn"):
            stale.unlink()
    scenes_dir.mkdir(exist_ok=True)
    settings = project_dir / "project.godot"
    existing = settings.read_text(encoding="utf-8") if settings.is_file() else ""
    if "run/main_scene" not in existing:
        # The probe asks scene.list which scene is the main one, so the project
        # has to declare one; scene.create must then create that file without
        # stealing the setting. The editor rewrites this file on save, so the key
        # is re-checked instead of assumed.
        settings.write_text(
            'config_version=5\n\n[application]\n\nconfig/name="g313_scene_list"\n'
            'run/main_scene="res://scenes/main.tscn"\n', encoding="utf-8")
    project = str(project_dir)
    ok = True

    def check(label, value, expected):
        nonlocal ok
        good = value == expected
        ok = ok and good
        print(f"  {'OK  ' if good else 'FAIL'} {label}: {value!r} (expected {expected!r})")

    with V2Engine(exe=DEFAULT_EXE, project=project, token="g313scene", headless=False, timeout=120.0) as engine:
        def tool(name, arguments, confirm=True):
            reply = engine.call("tools/call", {"name": name, "arguments": arguments, "confirm": confirm})
            payload = reply["result"]["structuredContent"]
            return payload.get("data", {}) if payload.get("ok") else {"error": payload.get("error") or payload.get("message") or "tool failed"}

        print("[1] create two scenes")
        sc = tool("scene.create", {"path": "res://scenes/main.tscn", "root_type": "Node2D", "root_name": "Main"})
        check("scene.create main", sc.get("error", ""), "")
        sc2 = tool("scene.create", {"path": "res://scenes/enemy.tscn", "root_type": "Node2D", "root_name": "Enemy", "open": False})
        check("scene.create enemy", sc2.get("error", ""), "")

        print("[2] scene.list")
        lst = tool("scene.list", {})
        check("error", lst.get("error", ""), "")
        rows = lst.get("scenes") or []
        paths = [row.get("path") for row in rows]
        print("    scenes:", paths)
        check("both listed", "res://scenes/main.tscn" in paths and "res://scenes/enemy.tscn" in paths, True)
        check("main_scene", lst.get("main_scene"), "res://scenes/main.tscn")
        check("main_scene_exists", lst.get("main_scene_exists"), True)
        print("    open_scenes:", lst.get("open_scenes"))
        print("    edited_scene:", lst.get("edited_scene"))
        check("count", lst.get("count"), 2)
        flags = {row.get("path"): (row.get("main"), row.get("open")) for row in rows}
        print("    flags:", flags)

    print("RESULT:", "PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
