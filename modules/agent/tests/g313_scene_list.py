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
    project = os.path.join(os.environ.get("TEMP") or ".", "g313_scene_list", "project")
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
