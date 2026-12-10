"""G23 persistent detached engine object handles.

engine.object is the lifecycle counterpart of engine.classdb / engine.call:
create -> get/set/call -> release. Objects are detached (not in the edited
scene), session-scoped, and released when the session closes. T3, dry-run.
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


def call_tool(engine: V2Engine, name: str, arguments: dict, dry_run: bool = False) -> dict:
    reply = engine.call("tools/call", {"name": name, "arguments": arguments, "dry_run": dry_run})
    if "error" in reply:
        return {"code": "rpc_error", "error": str(reply["error"])}
    envelope = reply.get("result", {}).get("structuredContent", {})
    data = dict(envelope.get("data") or {})
    data.setdefault("code", envelope.get("code"))
    return data


def engine_object(engine: V2Engine, **extra: object) -> dict:
    return call_tool(engine, "engine.object", dict(extra))


def engine_call(engine: V2Engine, **extra: object) -> dict:
    return call_tool(engine, "engine.call", dict(extra))


root = Path(tempfile.mkdtemp(prefix="g23-engine-object-test-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g20-project", project)
    with V2Engine(exe=args.exe, project=project, token="g23") as engine:
        tools = engine.call("tools/list", {})["result"]["tools"]
        names = {tool["name"] for tool in tools}
        check("tools list has engine.object", "engine.object" in names, sorted(names))
        check("tools list has engine.call", "engine.call" in names, sorted(names))
        check("tools list has at least 59 tools", len(names) >= 59, len(names))

        before = engine_object(engine, action="list")
        check("list starts empty", before.get("count") == 0, str(before))

        dry = call_tool(
            engine,
            "engine.object",
            {"action": "create", "class": "Node", "properties": {"name": "DryNode"}},
            dry_run=True,
        )
        check("create dry run is reported", dry.get("dry_run") is True, str(dry))
        check("create dry run would create", dry.get("would_create") is True, str(dry))
        check("create dry run lists properties", dry.get("properties") == ["name"], str(dry))
        check("create dry run has no handle", "handle" not in dry, str(dry))
        check("create dry run does not allocate", engine_object(engine, action="list").get("count") == 0, str(engine_object(engine, action="list")))

        node = engine_object(engine, action="create", **{"class": "Node", "properties": {"name": "G23Node"}})
        node_handle = int(node.get("handle", 0))
        check("create Node returns handle", node_handle > 0, str(node))
        check("create Node class", node.get("class") == "Node", str(node))
        check("create Node is not a resource", node.get("is_resource") is False, str(node))
        check("create Node is not refcounted", node.get("is_refcounted") is False, str(node))
        check("create Node applies properties", node.get("properties_applied") == ["name"], str(node))

        listed = engine_object(engine, action="list")
        check("list contains created handle", any(item.get("handle") == node_handle for item in listed.get("handles", [])), str(listed))
        check("list count is one", listed.get("count") == 1, str(listed))

        got = engine_object(engine, action="get", handle=node_handle, names=["name"])
        check("get returns name", got.get("properties", {}).get("name") == "G23Node", str(got))
        check("get reports count", got.get("count") == 1, str(got))
        check("get reports class", got.get("class") == "Node", str(got))

        all_props = engine_object(engine, action="get", handle=node_handle)
        check("get all returns properties", int(all_props.get("count", 0)) > 0, str(all_props))
        check("get all contains name", "name" in all_props.get("properties", {}), str(all_props))

        updated = engine_object(engine, action="set", handle=node_handle, properties={"name": "G23Renamed"})
        check("set returns changed names", updated.get("changed") == ["name"], str(updated))
        check("set reports old value", updated.get("old_values", {}).get("name") == "G23Node", str(updated))
        check("set reports new value", updated.get("new_values", {}).get("name") == "G23Renamed", str(updated))

        called = engine_object(engine, action="call", handle=node_handle, method="get_name")
        check("call get_name result", called.get("result") == "G23Renamed", str(called))
        check("call reports return type", called.get("return_type") == "StringName", str(called))

        has_method = engine_object(engine, action="call", handle=node_handle, method="has_method", args=["get_name"])
        check("call passes string args", has_method.get("result") is True, str(has_method))

        dry_call = call_tool(
            engine,
            "engine.object",
            {"action": "call", "handle": node_handle, "method": "set_name", "args": ["Dry"]},
            dry_run=True,
        )
        check("call dry run is reported", dry_call.get("dry_run") is True, str(dry_call))
        check("call dry run reports argc", dry_call.get("argc") == 1, str(dry_call))
        check("call dry run does not change name", engine_object(engine, action="get", handle=node_handle, names=["name"]).get("properties", {}).get("name") == "G23Renamed", str(dry_call))

        resource = engine_object(engine, action="create", **{"class": "Animation", "properties": {"length": 2.5}})
        resource_handle = int(resource.get("handle", 0))
        check("create Animation returns handle", resource_handle > 0, str(resource))
        check("Animation is a resource", resource.get("is_resource") is True, str(resource))
        check("Animation is refcounted", resource.get("is_refcounted") is True, str(resource))
        check("Animation property was applied", resource.get("properties_applied") == ["length"], str(resource))

        resource_get = engine_object(engine, action="get", handle=resource_handle, names=["length"])
        check("Animation length is readable", abs(float(resource_get.get("properties", {}).get("length", 0)) - 2.5) < 0.001, str(resource_get))

        resource_set = engine_object(engine, action="set", handle=resource_handle, properties={"length": 3.5})
        check("Animation length can be set", abs(float(resource_set.get("new_values", {}).get("length", 0)) - 3.5) < 0.001, str(resource_set))

        set_length = engine_object(engine, action="call", handle=resource_handle, method="set_length", args=[1.25])
        check("Animation set_length call succeeds", set_length.get("return_type") == "Nil", str(set_length))
        get_length = engine_object(engine, action="call", handle=resource_handle, method="get_length")
        check("Animation get_length reflects call", abs(float(get_length.get("result", 0)) - 1.25) < 0.001, str(get_length))

        missing_property = engine_object(engine, action="set", handle=node_handle, properties={"no_such_property": 1})
        check("unknown property is invalid_params", missing_property.get("code") == "invalid_params", str(missing_property))
        bad_type = engine_object(engine, action="set", handle=resource_handle, properties={"length": "bad"})
        check("bad property type is invalid_params", bad_type.get("code") == "invalid_params", str(bad_type))
        check("bad property reports expected", "FLOAT" in str(bad_type.get("expected", "")).upper(), str(bad_type))

        missing_get = engine_object(engine, action="get", handle=node_handle, names=["no_such_property"])
        check("unknown get property is invalid_params", missing_get.get("code") == "invalid_params", str(missing_get))
        check("unknown get property lists missing", missing_get.get("missing") == ["no_such_property"], str(missing_get))

        arity = engine_object(engine, action="call", handle=node_handle, method="set_name", args=["a", "b"])
        check("wrong arity is invalid_params", arity.get("code") == "invalid_params", str(arity))
        check("wrong arity reports got", arity.get("got") == 2, str(arity))

        blocked_method = engine_object(engine, action="call", handle=node_handle, method="free")
        check("destructive method is invalid_params", blocked_method.get("code") == "invalid_params", str(blocked_method))
        blocked_class = engine_object(engine, action="create", **{"class": "SceneTree"})
        check("blocked class is precondition_failed", blocked_class.get("code") == "precondition_failed", str(blocked_class))

        no_handle = engine_object(engine, action="get")
        check("get without handle is invalid_params", no_handle.get("code") == "invalid_params", str(no_handle))
        unknown_action = engine_object(engine, action="explode")
        check("unknown action is invalid_params", unknown_action.get("code") == "invalid_params", str(unknown_action))
        bad_limit = engine_object(engine, action="list", limit=0)
        check("zero list limit is invalid_params", bad_limit.get("code") == "invalid_params", str(bad_limit))

        dry_release = call_tool(engine, "engine.object", {"action": "release", "handle": node_handle}, dry_run=True)
        check("release dry run is reported", dry_release.get("dry_run") is True, str(dry_release))
        check("release dry run keeps handle alive", engine_object(engine, action="get", handle=node_handle, names=["name"]).get("code") == "ok", str(dry_release))

        released = engine_object(engine, action="release", handle=node_handle)
        check("release succeeds", released.get("released") is True, str(released))
        stale = engine_object(engine, action="get", handle=node_handle, names=["name"])
        check("released handle is stale", stale.get("code") == "stale_handle", str(stale))
        check("stale handle reports status", stale.get("status") == "stale", str(stale))
        check("release removes from list", all(item.get("handle") != node_handle for item in engine_object(engine, action="list").get("handles", [])), str(engine_object(engine, action="list")))

        engine_object(engine, action="release", handle=resource_handle)

        one_shot = engine_call(engine, **{"class": "Node", "method": "get_class"})
        check("engine.call still works", one_shot.get("result") == "Node", str(one_shot))
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"\nG23 engine object: {passed} passed, {failed} failed")
sys.exit(1 if failed else 0)
