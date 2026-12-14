"""G65 unified engine object layer.

engine.object gains attach/inspect and borrows existing scene nodes, resources
and editor-only Engine singletons. Existing get/set/call/release operate on the
same handle. Raw writes/calls on attached objects are confirmed and explicitly
report undo_recorded=false. T3, dry-run.
"""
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
args = parser.parse_args()

passed = 0
failed = 0


def check(name: str, condition: bool, detail: object = "") -> None:
    global passed, failed
    if condition:
        passed += 1
        print(f"PASS {name}")
    else:
        failed += 1
        print(f"FAIL {name} {detail}")


def call_tool(engine: V2Engine, name: str, arguments: dict, dry_run: bool = False,
              confirm: bool = False) -> dict:
    params = {"name": name, "arguments": arguments, "dry_run": dry_run}
    if confirm:
        params["confirm"] = True
    reply = engine.call("tools/call", params)
    if "error" in reply:
        return {"code": "rpc_error", "error": str(reply["error"])}
    envelope = reply.get("result", {}).get("structuredContent", {})
    data = dict(envelope.get("data") or {})
    data.setdefault("code", envelope.get("code"))
    return data


def engine_object(engine: V2Engine, confirm: bool = False, **extra: object) -> dict:
    return call_tool(engine, "engine.object", dict(extra), confirm=confirm)


root = Path(tempfile.mkdtemp(prefix="g65-unified-object-test-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g65-project", project)
    with V2Engine(exe=args.exe, project=project, token="g65") as engine:
        tools = engine.call("tools/list", {})["result"]["tools"]
        names = {tool["name"] for tool in tools}
        check("tools list has engine.object", "engine.object" in names, sorted(names))
        check("tool surface is shaped", len(names) > 0 and all("." in name for name in names), len(names))

        opened = engine.tool("scene.open", {"path": "res://main.tscn"})
        check("fixture scene opens", opened.get("data", {}).get("path") == "res://main.tscn", str(opened))

        dry = call_tool(engine, "engine.object",
                        {"action": "attach", "kind": "node", "path": "/root/Main/Child"}, dry_run=True)
        check("attach node dry run is reported", dry.get("dry_run") is True, str(dry))
        check("attach node dry run does not issue a handle", not dry.get("handle"), str(dry))

        child = engine_object(engine, action="attach", kind="node", path="/root/Main/Child")
        child_handle = int(child.get("handle", 0))
        check("attach scene node returns handle", child_handle > 0, str(child))
        check("attached node reports origin", child.get("origin") == "node", str(child))
        check("attached node reports class", child.get("class") == "Node2D", str(child))
        check("attached node reports label", child.get("label") == "/root/Main/Child", str(child))
        check("attached node is not owned", child.get("attached") is True, str(child))

        again = engine_object(engine, action="attach", kind="node", path="/root/Main/Child")
        check("second attach reuses the handle", again.get("handle") == child_handle, str(again))
        check("second attach reports existing", again.get("existing") is True, str(again))

        inspected = engine_object(engine, action="inspect", handle=child_handle, limit=200)
        prop_names = [item["name"] for item in inspected.get("properties", [])]
        method_names = [item["name"] for item in inspected.get("methods", [])]
        signal_names = [item["name"] for item in inspected.get("signals", [])]
        check("inspect reports attached metadata", inspected.get("attached") is True, str(inspected))
        check("inspect sees Node2D property position", "position" in prop_names, prop_names[:20])
        check("inspect sees set_position", "set_position" in method_names, method_names[:20])
        check("inspect sees Node signal tree_entered", "tree_entered" in signal_names, signal_names[:20])

        got = engine_object(engine, action="get", handle=child_handle, names=["position"])
        check("get attached property succeeds", got.get("code") == "ok", str(got))
        check("get attached property reports attached", got.get("attached") is True, str(got))

        raw_dry = call_tool(engine, "engine.object",
                            {"action": "set", "handle": child_handle, "properties": {"position": [25, 35]}},
                            dry_run=True)
        check("raw set dry run is reported", raw_dry.get("dry_run") is True, str(raw_dry))
        check("raw set dry run lists old value", "position" in raw_dry.get("old_values", {}), str(raw_dry))

        raw_blocked = engine_object(engine, action="set", handle=child_handle,
                                    properties={"position": [25, 35]})
        check("raw set on attached node needs confirmation",
              raw_blocked.get("code") == "confirmation_required", str(raw_blocked))
        check("raw set returns confirm_request", bool(raw_blocked.get("confirm_request")), str(raw_blocked))
        check("raw set returns a usable token", bool(raw_blocked.get("confirm_token")), str(raw_blocked))

        raw_set = engine_object(engine, action="set", handle=child_handle,
                                properties={"position": [25, 35]}, confirm=True)
        check("confirmed raw set succeeds", raw_set.get("code") == "ok", str(raw_set))
        check("raw set reports attached", raw_set.get("attached") is True, str(raw_set))
        check("raw set reports raw", raw_set.get("raw") is True, str(raw_set))
        check("raw set reports undo_recorded=false", raw_set.get("undo_recorded") is False, str(raw_set))
        check("raw set readback matches", "25" in str(raw_set.get("new_values", {}).get("position")) and
              "35" in str(raw_set.get("new_values", {}).get("position")), str(raw_set))

        read_only = engine_object(engine, action="call", handle=child_handle, method="get_position")
        check("read-only method call needs no confirmation", read_only.get("code") == "ok", str(read_only))
        check("read-only call returns position", "25" in str(read_only.get("result")) and
              "35" in str(read_only.get("result")), str(read_only))

        call_blocked = engine_object(engine, action="call", handle=child_handle,
                                     method="set_position", args=[[50, 60]])
        check("mutating method call needs confirmation",
              call_blocked.get("code") == "confirmation_required", str(call_blocked))
        called = engine_object(engine, action="call", handle=child_handle,
                               method="set_position", args=[[50, 60]], confirm=True)
        check("confirmed mutating call succeeds", called.get("code") == "ok", str(called))
        check("mutating call reports undo_recorded=false", called.get("undo_recorded") is False, str(called))
        after_call = engine_object(engine, action="call", handle=child_handle, method="get_position")
        check("mutating call readback matches", "50" in str(after_call.get("result")) and
              "60" in str(after_call.get("result")), str(after_call))

        root_node = engine_object(engine, action="attach", kind="node", path="/root/Main")
        root_handle = int(root_node.get("handle", 0))
        check("attach edited scene root", root_handle > 0, str(root_node))
        root_inspect = engine_object(engine, action="inspect", handle=root_handle, names=["counter", "bump"])
        root_props = [item["name"] for item in root_inspect.get("properties", [])]
        root_methods = [item["name"] for item in root_inspect.get("methods", [])]
        check("inspect sees script property", "counter" in root_props, root_props)
        check("inspect sees script method", "bump" in root_methods, root_methods)
        check("inspect reports script path", root_inspect.get("script") == "res://main.gd", str(root_inspect))

        counter_call = engine_object(engine, action="call", handle=root_handle, method="get_counter")
        check("custom script getter call runs", counter_call.get("code") == "ok", str(counter_call))

        bump_blocked = engine_object(engine, action="call", handle=root_handle, method="bump", args=[5])
        check("custom script mutation needs confirmation",
              bump_blocked.get("code") == "confirmation_required", str(bump_blocked))
        bumped = engine_object(engine, action="call", handle=root_handle, method="bump", args=[5], confirm=True)
        check("custom script method runs after confirmation", bumped.get("result") == 5, str(bumped))
        counter = engine_object(engine, action="get", handle=root_handle, names=["counter"])
        check("custom script property is readable", counter.get("properties", {}).get("counter") == 5, str(counter))

        resource = engine_object(engine, action="attach", kind="resource", path="res://probe.tres")
        resource_handle = int(resource.get("handle", 0))
        check("attach resource returns handle", resource_handle > 0, str(resource))
        check("resource origin", resource.get("origin") == "resource", str(resource))
        check("resource class", resource.get("class") == "Animation", str(resource))
        length = engine_object(engine, action="get", handle=resource_handle, names=["length"])
        check("resource property is readable", abs(float(length.get("properties", {}).get("length", 0)) - 2.5) < 0.001, str(length))
        resource_blocked = engine_object(engine, action="set", handle=resource_handle, properties={"length": 3.5})
        check("resource raw set needs confirmation",
              resource_blocked.get("code") == "confirmation_required", str(resource_blocked))
        resource_set = engine_object(engine, action="set", handle=resource_handle,
                                     properties={"length": 3.5}, confirm=True)
        check("resource raw set succeeds", resource_set.get("code") == "ok", str(resource_set))
        check("resource raw set readback",
              abs(float(resource_set.get("new_values", {}).get("length", 0)) - 3.5) < 0.001, str(resource_set))

        editor = engine_object(engine, action="attach", kind="singleton", name="EditorInterface")
        editor_handle = int(editor.get("handle", 0))
        check("attach EditorInterface singleton", editor_handle > 0, str(editor))
        check("singleton origin", editor.get("origin") == "singleton", str(editor))
        check("singleton class", editor.get("class") == "EditorInterface", str(editor))

        scale = engine_object(engine, action="call", handle=editor_handle, method="get_editor_scale")
        check("EditorInterface read-only call", scale.get("code") == "ok", str(scale))
        check("EditorInterface scale is numeric", isinstance(scale.get("result"), (int, float)), str(scale))

        edited_root = engine_object(engine, action="call", handle=editor_handle, method="get_edited_scene_root")
        check("returned scene node is auto-handled", edited_root.get("result", {}).get("handle") == root_handle, str(edited_root))
        check("auto-handled result keeps class", edited_root.get("result", {}).get("class") == "Node", str(edited_root))

        selection = engine_object(engine, action="call", handle=editor_handle, method="get_selection")
        selection_handle = int(selection.get("result", {}).get("handle", 0))
        check("returned EditorSelection is auto-handled", selection_handle > 0, str(selection))
        selected = engine_object(engine, action="call", handle=selection_handle, method="get_selected_nodes")
        check("returned node array is readable", selected.get("code") == "ok" and isinstance(selected.get("result"), list), str(selected))

        renderer = engine_object(engine, action="attach", kind="singleton", name="RenderingServer")
        renderer_handle = int(renderer.get("handle", 0))
        check("attach RenderingServer singleton", renderer_handle > 0, str(renderer))
        check("RenderingServer origin", renderer.get("origin") == "singleton", str(renderer))
        adapter = engine_object(engine, action="call", handle=renderer_handle, method="get_video_adapter_name")
        check("RenderingServer read-only call", adapter.get("code") == "ok", str(adapter))
        check("RenderingServer returns an adapter name", isinstance(adapter.get("result"), str), str(adapter))

        physics_server = engine_object(engine, action="attach", kind="singleton", name="PhysicsServer2D")
        physics_handle = int(physics_server.get("handle", 0))
        check("attach PhysicsServer2D singleton", physics_handle > 0, str(physics_server))
        check("PhysicsServer2D class", physics_server.get("class") == "PhysicsServer2D", str(physics_server))

        blocked_os = engine_object(engine, action="attach", kind="singleton", name="OS")
        check("non-editor singleton is rejected", blocked_os.get("code") == "precondition_failed", str(blocked_os))
        blocked_path = engine_object(engine, action="attach", kind="resource", path="user://probe.tres")
        check("resource outside res:// is rejected", blocked_path.get("code") == "invalid_params", str(blocked_path))
        missing_resource = engine_object(engine, action="attach", kind="resource", path="res://missing.tres")
        check("missing resource is not_found", missing_resource.get("code") == "not_found", str(missing_resource))
        bad_kind = engine_object(engine, action="attach", kind="nonsense", path="/root/Main")
        check("unknown attach kind is invalid_params", bad_kind.get("code") == "invalid_params", str(bad_kind))
        bad_node = engine_object(engine, action="attach", kind="node", path="/root/Main/NotThere")
        check("missing node is not_found", bad_node.get("code") == "not_found", str(bad_node))
        outside_node = engine_object(engine, action="attach", kind="node", path="/root/NotThere")
        check("node outside edited scene is invalid_params", outside_node.get("code") == "invalid_params", str(outside_node))

        released = engine_object(engine, action="release", handle=child_handle)
        check("release attached handle succeeds", released.get("released") is True, str(released))
        check("release preserves borrowed node", released.get("object_preserved") is True, str(released))
        reattached = engine_object(engine, action="attach", kind="node", path="/root/Main/Child")
        check("borrowed node survives release", reattached.get("code") == "ok" and int(reattached.get("handle", 0)) > 0, str(reattached))

        listed = engine_object(engine, action="list", limit=100)
        handles = listed.get("handles", [])
        child_entries = [item for item in handles if item.get("origin") == "node"]
        check("list exposes attached node entries", len(child_entries) >= 1, str(listed))
        check("list exposes attached flag", all("attached" in item for item in handles), str(handles)[:500])
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"\nG65 unified object layer: {passed} passed, {failed} failed")
sys.exit(1 if failed else 0)
