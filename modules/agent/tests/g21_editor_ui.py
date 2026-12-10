"""G21 high-level editor UI tools.

The fixture adds a real EditorPlugin dock with deterministic buttons, a line
edit, an option button, a menu button and an AcceptDialog. Tests operate through
editor.ui_query / editor.ui_edit / editor.ui_act only; they never call into the
plugin directly.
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


def query(engine: V2Engine, **extra: object) -> dict:
    return call_tool(engine, "editor.ui_query", dict(extra))


def edit(engine: V2Engine, **extra: object) -> dict:
    return call_tool(engine, "editor.ui_edit", dict(extra))


def act(engine: V2Engine, **extra: object) -> dict:
    return call_tool(engine, "editor.ui_act", dict(extra))


def node_by_text(data: dict, text: str) -> dict | None:
    for node in data.get("nodes", []):
        if node.get("text") == text:
            return node
    return None


def status(engine: V2Engine) -> str:
    data = query(engine, query="G21Status", limit=20, visible_only=False)
    node = node_by_text(data, "G21Status") if data.get("nodes") else None
    if node is None:
        for candidate in data.get("nodes", []):
            if candidate.get("name") == "G21Status":
                node = candidate
                break
    return str(node.get("text", "")) if node else ""


root = Path(tempfile.mkdtemp(prefix="g21-ui-test-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g21-project", project)
    with V2Engine(exe=args.exe, project=project, token="g21") as engine:
        tools = engine.call("tools/list", {})["result"]["tools"]
        names = {tool["name"] for tool in tools}
        check("tools list has editor.ui_query", "editor.ui_query" in names, sorted(names))
        check("tools list has editor.ui_edit", "editor.ui_edit" in names, sorted(names))
        check("tools list has editor.ui_act", "editor.ui_act" in names, sorted(names))
        check("tools list has at least 59 tools", len(names) >= 59, len(names))

        press = query(engine, query="G21 Press", visible_only=False)
        press_node = node_by_text(press, "G21 Press")
        check("query finds a button by label", press_node is not None, str(press))
        check("query reports button type", press_node is not None and press_node.get("type") == "Button", str(press_node))
        check("query reports button kind", press_node is not None and press_node.get("kind") == "button", str(press_node))
        check("query reports visibility", press_node is not None and press_node.get("visible") is False, str(press_node))
        check("query returns a path", press_node is not None and str(press_node.get("path", "")).startswith("/root/"), str(press_node))

        insensitive = query(engine, query="g21 press", visible_only=False)
        check("query is case insensitive", node_by_text(insensitive, "G21 Press") is not None, str(insensitive))

        line_lookup = query(engine, query="G21Line", kind="LineEdit", limit=10, visible_only=False)
        line_node = next((n for n in line_lookup.get("nodes", []) if n.get("name") == "G21Line"), None)
        check("query filters by kind", line_node is not None and line_node.get("kind") == "line_edit", str(line_lookup))
        line_path = str(line_node.get("path")) if line_node else ""

        limited = query(engine, query="G21", limit=1, visible_only=False)
        check("limit truncates", limited.get("truncated") is True and int(limited.get("returned", 0)) == 1, str(limited))
        check("limit reports matched", int(limited.get("matched", 0)) > 1, str(limited))

        hidden_dialog = query(engine, query="G21 Dialog")
        check("hidden dialog is omitted by default", node_by_text(hidden_dialog, "G21 Dialog") is None, str(hidden_dialog))
        hidden_dialog = query(engine, query="G21 Dialog", visible_only=False)
        dialog_node = node_by_text(hidden_dialog, "G21 Dialog")
        check("visible_only=false finds hidden dialog", dialog_node is not None, str(hidden_dialog))
        check("dialog node is a dialog", dialog_node is not None and dialog_node.get("kind") == "dialog", str(dialog_node))
        check("dialog exposes body text", dialog_node is not None and dialog_node.get("dialog", {}).get("text") == "G21 dialog body", str(dialog_node))
        check("dialog exposes ok text", dialog_node is not None and dialog_node.get("dialog", {}).get("ok_text") == "Apply", str(dialog_node))

        dialogs = query(engine, action="dialogs", visible_only=False)
        check("dialogs action returns dialog rows", any(n.get("kind") == "dialog" for n in dialogs.get("nodes", [])), str(dialogs))

        menu_lookup = query(engine, query="G21 Menu", visible_only=False, include_menu_items=True, limit=200)
        menu_nodes = [n for n in menu_lookup.get("nodes", []) if any(item.get("text") == "One" for item in n.get("items", []))]
        check("query can include popup menu items", bool(menu_nodes), str(menu_lookup))

        changed = edit(engine, action="set_text", target=line_path, value="hello")
        check("edit set_text succeeds", changed.get("code") == "ok" and changed.get("text") == "hello", str(changed))
        check("set_text emits text_changed", status(engine) == "text:hello", status(engine))

        dry = call_tool(engine, "editor.ui_edit", {"action": "set_text", "target": line_path, "value": "dry"}, dry_run=True)
        check("edit dry run is reported", dry.get("dry_run") is True, str(dry))
        check("edit dry run does not change text", status(engine) == "text:hello", status(engine))

        selected = edit(engine, action="select", target="G21Option", value="Beta")
        check("edit select option succeeds", selected.get("selected") == 1 and selected.get("selected_text") == "Beta", str(selected))
        check("select emits item_selected", status(engine) == "option:Beta", status(engine))

        bad_option = edit(engine, action="select", target="G21Option", value="NoSuchItem")
        check("select unknown item is not_found", bad_option.get("code") == "not_found", str(bad_option))

        focused = edit(engine, action="focus", target=line_path)
        check("edit focus succeeds", focused.get("focused") is True, str(focused))
        focused_query = query(engine, query="G21Line", kind="LineEdit", visible_only=False)
        focused_line = next((n for n in focused_query.get("nodes", []) if n.get("name") == "G21Line"), None)
        check("focus is visible in query", focused_line is not None and focused_line.get("focused") is True, str(focused_query))

        wrong_type = edit(engine, action="set_text", target="G21 Press", value="x")
        check("set_text on a button is unsupported", wrong_type.get("code") == "unsupported", str(wrong_type))
        missing = edit(engine, action="set_text", target="NoSuchControl", value="x")
        check("missing edit target is not_found", missing.get("code") == "not_found", str(missing))
        bad_edit_action = edit(engine, action="explode", target="G21 Press")
        check("unknown edit action is invalid_params", bad_edit_action.get("code") == "invalid_params", str(bad_edit_action))

        pressed = act(engine, action="press", target="G21 Press")
        check("act press succeeds", pressed.get("pressed") is True, str(pressed))
        check("press invokes the button handler", status(engine) == "pressed", status(engine))

        dry_press = call_tool(engine, "editor.ui_act", {"action": "press", "target": "G21 Press"}, dry_run=True)
        check("act dry run is reported", dry_press.get("dry_run") is True, str(dry_press))
        check("act dry run does not press", status(engine) == "pressed", status(engine))

        disabled = act(engine, action="press", target="G21 Disabled")
        check("disabled button is precondition_failed", disabled.get("code") == "precondition_failed", str(disabled))

        ambiguous = act(engine, action="press", target="G21 Duplicate")
        check("ambiguous target is conflict", ambiguous.get("code") == "conflict", str(ambiguous))
        check("ambiguous target lists candidates", len(ambiguous.get("candidates", [])) >= 2, str(ambiguous))

        menu_act = act(engine, action="menu", target="G21 Menu", value="Two")
        check("act menu succeeds", menu_act.get("applied") is True, str(menu_act))
        check("menu activates item handler", status(engine) == "menu:Two", status(engine))

        bad_menu = act(engine, action="menu", target="G21 Menu", value="NoSuchItem")
        check("unknown menu item is not_found", bad_menu.get("code") == "not_found", str(bad_menu))

        opened = act(engine, action="press", target="G21 Open Dialog")
        check("open dialog button presses", opened.get("pressed") is True, str(opened))
        check("dialog open handler runs", status(engine) == "dialog:opened", status(engine))
        visible_dialogs = query(engine, action="dialogs", visible_only=True)
        check("open dialog is visible", any(n.get("title") == "G21 Dialog" for n in visible_dialogs.get("nodes", [])), str(visible_dialogs))

        dry_accept = call_tool(engine, "editor.ui_act", {"action": "dialog", "target": "G21 Dialog", "value": "accept"}, dry_run=True)
        check("dialog dry run is reported", dry_accept.get("dry_run") is True, str(dry_accept))
        check("dialog dry run keeps it open", status(engine) == "dialog:opened", status(engine))

        accepted = act(engine, action="dialog", target="G21 Dialog", value="accept")
        check("dialog accept succeeds", accepted.get("applied") is True and accepted.get("visible_after") is False, str(accepted))
        check("dialog confirmed handler runs", status(engine) == "dialog:accepted", status(engine))

        act(engine, action="press", target="G21 Open Dialog")
        cancelled = act(engine, action="dialog", target="G21 Dialog", value="cancel")
        check("dialog cancel succeeds", cancelled.get("applied") is True, str(cancelled))
        check("dialog cancelled handler runs", status(engine) == "dialog:cancelled", status(engine))

        bad_dialog = act(engine, action="dialog", target="G21 Press", value="accept")
        check("dialog on a button is unsupported", bad_dialog.get("code") == "unsupported", str(bad_dialog))
        bad_act_action = act(engine, action="explode", target="G21 Press")
        check("unknown act action is invalid_params", bad_act_action.get("code") == "invalid_params", str(bad_act_action))
        no_target = act(engine, action="press")
        check("act without target is invalid_params", no_target.get("code") == "invalid_params", str(no_target))

        zero_limit = query(engine, limit=0)
        check("query limit zero is invalid_params", zero_limit.get("code") == "invalid_params", str(zero_limit))
        bad_query_action = query(engine, action="explode")
        check("unknown query action is invalid_params", bad_query_action.get("code") == "invalid_params", str(bad_query_action))
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"\nG21 editor UI: {passed} passed, {failed} failed")
sys.exit(1 if failed else 0)
