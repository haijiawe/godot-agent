"""G191 read-only engine diagnostics.

Exercises engine.info and engine.monitor against a real headless editor:
singleton snapshots, section selection, monitor listing and value reads.
"""
from __future__ import annotations

import argparse
import shutil
import sys
import tempfile
import time
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "benchmarks"))
from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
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


def raw_tool(engine: V2Engine, name: str, arguments: dict) -> dict:
    reply = engine.call("tools/call", {"name": name, "arguments": arguments, "dry_run": False})
    if "error" in reply:
        return {"code": "rpc_error", "error": str(reply["error"]), "data": {}}
    return reply["result"]["structuredContent"]


root = Path(tempfile.mkdtemp(prefix="g191-engine-info-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g189-project", project)
    with V2Engine(exe=args.exe, project=project, token="g191") as engine:
        time.sleep(5)
        tools = engine.call("tools/list", {})["result"]["tools"]
        names = {tool["name"] for tool in tools}
        for name in ("engine.info", "engine.monitor"):
            check(f"tools list has {name}", name in names, sorted(names))

        info = raw_tool(engine, "engine.info", {"section": "all"})
        check("info all ok", info.get("code") == "ok", info)
        for section in ("engine", "system", "display", "audio", "render", "time"):
            check(f"info has {section}", section in info.get("data", {}), info.get("data"))
        engine_data = info["data"]["engine"]
        check("info engine available", engine_data.get("available") is True, engine_data)
        check("info engine version", "string" in engine_data.get("version", {}), engine_data)
        check("info editor hint", engine_data.get("editor_hint") is True, engine_data)
        check("info frames drawn", int(engine_data.get("frames_drawn", -1)) >= 0, engine_data)
        system = info["data"]["system"]
        check("info system available", system.get("available") is True, system)
        check("info system processor", int(system.get("processor_count", 0)) >= 1, system)
        check("info system memory", isinstance(system.get("memory"), dict), system)
        display = info["data"]["display"]
        check("info display available", display.get("available") is True, display)
        check("info display screen size", int(display.get("screen_width", 0)) >= 0, display)
        audio = info["data"]["audio"]
        check("info audio available", audio.get("available") is True, audio)
        check("info audio bus count", int(audio.get("bus_count", 0)) >= 1, audio)
        render = info["data"]["render"]
        check("info render available", render.get("available") is True, render)
        check("info render driver", isinstance(render.get("driver"), str), render)
        time_data = info["data"]["time"]
        check("info time available", time_data.get("available") is True, time_data)
        check("info time unix", float(time_data.get("unix_time", 0)) > 1_600_000_000, time_data)
        check("info time datetime", isinstance(time_data.get("datetime"), dict), time_data)

        only_time = raw_tool(engine, "engine.info", {"section": "time"})
        check("info only time", only_time.get("code") == "ok" and "time" in only_time["data"], only_time)
        check("info only time shape", "engine" not in only_time["data"], only_time)

        bad_section = raw_tool(engine, "engine.info", {"section": "bogus"})
        check("info bad section", bad_section.get("code") == "invalid_params", bad_section)
        check("info bad section params", "expected" in bad_section.get("data", {}) or "allowed" in bad_section.get("data", {}), bad_section)

        listing = raw_tool(engine, "engine.monitor", {"action": "list"})
        check("monitor list ok", listing.get("code") == "ok", listing)
        monitors = listing.get("data", {}).get("monitors", [])
        check("monitor list count", len(monitors) >= 40, listing)
        monitor_names = {entry["name"] for entry in monitors}
        for name in ("time/fps", "memory/static", "object/nodes", "raster/total_draw_calls"):
            check(f"monitor list has {name}", name in monitor_names, sorted(monitor_names))
        fps_entry = next(entry for entry in monitors if entry["name"] == "time/fps")
        check("monitor fps type", fps_entry.get("type") == "quantity", fps_entry)

        values = raw_tool(engine, "engine.monitor", {"names": ["time/fps", "object/nodes", "memory/static"]})
        check("monitor get ok", values.get("code") == "ok", values)
        items = values.get("data", {}).get("monitors", [])
        check("monitor get count", len(items) == 3, values)
        check("monitor get names", [item["name"] for item in items] == ["time/fps", "object/nodes", "memory/static"], values)
        check("monitor get values numeric", all(isinstance(item.get("value"), (int, float)) for item in items), items)
        check("monitor object count", int(items[1].get("value", -1)) >= 0, items)

        unknown = raw_tool(engine, "engine.monitor", {"names": ["time/nope"]})
        check("monitor unknown", unknown.get("code") == "not_found", unknown)

        all_values = raw_tool(engine, "engine.monitor", {})
        check("monitor default all ok", all_values.get("code") == "ok", all_values)
        check("monitor default all count", int(all_values["data"].get("returned", 0)) >= 40, all_values)
        check("monitor default all truncated", all_values["data"].get("truncated") is False, all_values)

        limited = raw_tool(engine, "engine.monitor", {"limit": 2})
        check("monitor limit returned", int(limited["data"].get("returned", 0)) == 2, limited)
        check("monitor limit truncated", limited["data"].get("truncated") is True, limited)

        bad_limit = raw_tool(engine, "engine.monitor", {"limit": 0})
        check("monitor bad limit", bad_limit.get("code") == "invalid_params", bad_limit)
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"G191_RESULT={'PASS' if failed == 0 else 'FAIL'} passed={passed} failed={failed}")
raise SystemExit(0 if failed == 0 else 1)
