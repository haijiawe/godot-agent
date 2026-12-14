import os
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(r"D:\godot-master\godot-master\modules\agent\benchmarks")))
from g11_v2 import V2Engine

project = Path(os.environ["TEMP"]) / "g314_ecology" / "project"
with V2Engine(exe=Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.exe"), project=project, token="g400ui", headless=True, timeout=300.0) as engine:
    def call(name, args):
        reply = engine.call("tools/call", {"name": name, "arguments": args, "confirm": True})
        return reply["result"]["structuredContent"]
    print("new:", call("editor.ui_act", {"action": "press", "target": "ChatNewButton"}))
    time.sleep(2)
    for i in range(30):
        q = call("editor.ui_query", {"query": "ChatInput", "limit": 20, "visible_only": False})
        if q.get("ok"):
            break
        time.sleep(1)
    print("ready after", i, "secs")
    q = call("editor.ui_query", {"query": "ChatInput", "limit": 20, "visible_only": False})
    print("query:", q)
    nodes = q.get("data", {}).get("nodes", [])
    for n in nodes:
        print("node:", n.get("name"), n.get("class"), n.get("path"), n.get("visible"), n.get("text"))
    print("edit:", call("editor.ui_edit", {"action": "set_text", "target": "ChatInput", "value": "hello"}))
    q2 = call("editor.ui_query", {"query": "ChatInput", "limit": 20, "visible_only": False})
    print("after:", [(n.get("name"), n.get("text"), n.get("value")) for n in q2.get("data", {}).get("nodes", [])])
