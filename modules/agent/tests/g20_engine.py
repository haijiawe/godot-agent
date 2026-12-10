"""G20 high-level ClassDB reflection and one-shot engine calls.

The fixture is a minimal project. engine.classdb is read-only; engine.call is a
T3 tool that instantiates a class, optionally sets properties and calls one
method, then releases the instance. No persistent object handles are exposed.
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


def classdb(engine: V2Engine, **extra: object) -> dict:
    return call_tool(engine, "engine.classdb", dict(extra))


def engine_call(engine: V2Engine, **extra: object) -> dict:
    return call_tool(engine, "engine.call", dict(extra))


root = Path(tempfile.mkdtemp(prefix="g20-engine-test-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g20-project", project)
    with V2Engine(exe=args.exe, project=project, token="g20") as engine:
        tools = engine.call("tools/list", {})["result"]["tools"]
        names = {tool["name"] for tool in tools}
        check("tools list has engine.classdb", "engine.classdb" in names, sorted(names))
        check("tools list has engine.call", "engine.call" in names, sorted(names))
        check("tools list has engine.object", "engine.object" in names, sorted(names))
        check("tools list has at least 59 tools", len(names) >= 59, len(names))

        listing = classdb(engine, action="list", limit=3)
        check("list action is list", listing.get("action") == "list", str(listing))
        check("list returns requested rows", int(listing.get("returned", -1)) == 3, str(listing))
        check("list reports more classes", listing.get("truncated") is True, str(listing))
        check("class catalog is non-trivial", int(listing.get("total_classes", 0)) > 500, str(listing))
        listed = [item["name"] for item in listing.get("classes", [])]
        check("class list is sorted", listed == sorted(listed), listed)
        check("class list starts at the beginning", listed[0] <= listed[-1], listed)

        node_classes = classdb(engine, action="list", query="node2d", limit=20)
        node_names = [item["name"] for item in node_classes.get("classes", [])]
        check("query is case insensitive", "Node2D" in node_names, node_names)
        check("query filters unrelated classes", all("node2d" in name.lower() for name in node_names), node_names)

        instantiable = classdb(engine, action="list", instantiable_only=True, limit=20)
        check("instantiable filter has rows", int(instantiable.get("matched", 0)) > 0, str(instantiable))
        check("instantiable filter only returns concrete classes", all(item["instantiable"] is True for item in instantiable.get("classes", [])), str(instantiable))

        node = classdb(engine, action="describe", **{"class": "Node"}, include_inherited=False)
        check("describe class name", node.get("class") == "Node", str(node))
        check("describe inherits", node.get("inherits") == "Object", str(node))
        check("describe instantiable", node.get("instantiable") is True, str(node))
        method_names = [item["name"] for item in node.get("methods", [])]
        check("describe has get_name", "get_name" in method_names, method_names[:20])
        check("describe has add_child", "add_child" in method_names, method_names[:20])
        check("describe omits inherited methods", "get_instance_id" not in method_names, method_names[:20])
        property_names = [item["name"] for item in node.get("properties", [])]
        check("describe has name property", "name" in property_names, property_names)
        check("describe omits internal groups", "Process" not in property_names and "Thread Group" not in property_names, property_names)
        signal_names = [item["name"] for item in node.get("signals", [])]
        check("describe has ready signal", "ready" in signal_names, signal_names)
        check("describe has constants", len(node.get("constants", [])) > 0, str(node.get("constants")))
        check("describe method args are typed", all(isinstance(arg.get("type"), str) for item in node.get("methods", []) for arg in item.get("args", [])), str(node.get("methods", [])[:1]))

        shallow = classdb(engine, action="describe", **{"class": "Node"}, include_methods=False)
        check("describe can omit methods", shallow.get("methods") == [], str(shallow))
        check("describe keeps properties when methods omitted", any(item["name"] == "name" for item in shallow.get("properties", [])), str(shallow))

        missing_class = classdb(engine, action="describe", **{"class": "NoSuchClass"})
        check("unknown class is not_found", missing_class.get("code") == "not_found", str(missing_class))
        no_class = classdb(engine, action="describe")
        check("describe without class is invalid_params", no_class.get("code") == "invalid_params", str(no_class))
        bad_action = classdb(engine, action="explode")
        check("unknown action is invalid_params", bad_action.get("code") == "invalid_params", str(bad_action))
        bad_limit = classdb(engine, action="list", limit=0)
        check("zero limit is invalid_params", bad_limit.get("code") == "invalid_params", str(bad_limit))
        too_many = classdb(engine, action="list", limit=1001)
        check("too many classes is invalid_params", too_many.get("code") == "invalid_params", str(too_many))

        get_class = engine_call(engine, **{"class": "Node", "method": "get_class"})
        check("engine call succeeds", get_class.get("ok") is True, str(get_class))
        check("engine call returns result", get_class.get("result") == "Node", str(get_class))
        check("engine call reports ms", isinstance(get_class.get("ms"), int), str(get_class))

        set_name = engine_call(engine, **{"class": "Node", "method": "set_name", "args": ["G20"], "properties": {"name": "Before"}})
        check("engine call sets properties first", set_name.get("properties", {}).get("name") == "G20", str(set_name))
        check("void method returns null", set_name.get("result") is None, str(set_name))

        has_method = engine_call(engine, **{"class": "Node", "method": "has_method", "args": ["get_class"]})
        check("engine call passes args", has_method.get("result") is True, str(has_method))

        null_object = engine_call(engine, **{"class": "Node", "method": "get_parent"})
        check("null object result is null", null_object.get("result") is None, str(null_object))

        children = engine_call(engine, **{"class": "Node", "method": "get_children"})
        check("array result is preserved", children.get("result") == [], str(children))

        dry = call_tool(engine, "engine.call", {"class": "Node", "method": "get_class", "properties": {"name": "Dry"}}, dry_run=True)
        check("dry run is reported", dry.get("dry_run") is True, str(dry))
        check("dry run lists properties", dry.get("would_set") == ["name"], str(dry))
        check("dry run has no result", "result" not in dry, str(dry))

        abstract = engine_call(engine, **{"class": "CanvasItem", "method": "get_class"})
        check("abstract class is precondition_failed", abstract.get("code") == "precondition_failed", str(abstract))
        bad_method = engine_call(engine, **{"class": "Node", "method": "no_such_method"})
        check("missing method is precondition_failed", bad_method.get("code") == "precondition_failed", str(bad_method))
        check("missing method phase is call", bad_method.get("phase") == "call", str(bad_method))
        bad_property = engine_call(engine, **{"class": "Node", "method": "get_class", "properties": {"no_such_property": 1}})
        check("unknown property is precondition_failed", bad_property.get("code") == "precondition_failed", str(bad_property))
        check("unknown property phase is set", bad_property.get("phase") == "set", str(bad_property))
        destructive = engine_call(engine, **{"class": "Node", "method": "queue_free"})
        check("destructive method is rejected", destructive.get("code") == "invalid_params", str(destructive))
        unknown_call = engine_call(engine, **{"class": "NoSuchClass", "method": "x"})
        check("unknown call class is not_found", unknown_call.get("code") == "not_found", str(unknown_call))
        no_method_arg = engine_call(engine, **{"class": "Node"})
        check("call without method is invalid_params", no_method_arg.get("code") == "invalid_params", str(no_method_arg))
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"\nG20 engine reflection: {passed} passed, {failed} failed")
sys.exit(1 if failed else 0)
