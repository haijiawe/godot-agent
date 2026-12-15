"""Verbose transcript probe: thinking, every tool step, and the visible mode chip.

The user's complaint was "I cannot see what the agent thought or did". Standard
mode folds both. This probe sends one prompt that makes the model plan, call a
tool and answer, then checks that Verbose leaves all of it in the transcript and
that the composer chip can switch modes without a command.
"""

import os
import shutil
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "benchmarks"))
from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402

PROMPT = "先一句话说你的计划，再调用 workspace.read 读取 res://polish_target.gd 一次，然后用一句话总结文件内容。"


def _app_file(name: str) -> Path:
    base = Path(os.environ["APPDATA"]) / "Godot" / "app_userdata"
    direct = base / "G314 Ecology" / "agent" / name
    if direct.exists():
        return direct
    matches = sorted(base.glob(f"*/agent/{name}"), key=lambda item: item.stat().st_mtime)
    return matches[-1] if matches else direct


def main() -> int:
	from harness import live_endpoint_problem

	problem = live_endpoint_problem()
	if problem:
		print(f"PROBE_SKIP={problem}")
		return 0

	project = Path(os.environ["TEMP"]) / "g314_ecology" / "project"
	shot_dir = Path(r"D:\godot-master\dsh2-shots")
	settings = Path(os.environ["APPDATA"]) / "Godot" / "editor_settings-4.8.tres"
	if settings.exists():
		raw_settings = settings.read_text(encoding="utf-8")
		raw_settings = raw_settings.replace('agent/llm/view_mode = "standard"', 'agent/llm/view_mode = "verbose"')
		settings.write_text(raw_settings, encoding="utf-8")
	(project / "polish_target.gd").write_text(
		"extends Node\n\n# g328 verbose target\nfunc _ready() -> void:\n\tprint(\"verbose\")\n",
		encoding="utf-8",
	)
	ok = True

	def check(label, value, expected):
		nonlocal ok
		good = value == expected
		ok = ok and good
		print(f"  {'OK  ' if good else 'FAIL'} {label}: {value!r} (expected {expected!r})")

	with V2Engine(exe=DEFAULT_EXE, project=project, token="g328verbose", headless=False, timeout=300.0) as engine:
		def tool(name, arguments, confirm=True):
			reply = engine.call("tools/call", {"name": name, "arguments": arguments, "confirm": confirm})
			payload = reply["result"]["structuredContent"]
			return payload.get("data", {}) if payload.get("ok") else {"error": payload.get("code")}

		def nodes(query, limit=32, visible=True):
			return tool("editor.ui_query", {"query": query, "limit": limit, "visible_only": visible}).get("nodes") or []

		def texts(query, limit=32):
			return [str(n.get("text", "")) for n in nodes(query, limit) if str(n.get("text", ""))]

		def send(prompt):
			tool("editor.ui_edit", {"action": "focus", "target": "ChatInput"})
			typed = tool("editor.ui_edit", {"action": "set_text", "target": "ChatInput", "value": prompt})
			assert str(typed.get("text", "")) == prompt, "prompt did not take"
			tool("editor.ui_act", {"action": "key", "value": "Enter", "target": "ChatInput"})

		def wait_done(label):
			deadline = time.time() + 240.0
			while time.time() < deadline:
				time.sleep(2.0)
				status = " | ".join(texts("ChatStatus", 4))
				if "Done" in status or "Failed" in status:
					print(f"    {label}: {status[:90]}")
					return status
			print(f"    {label}: timeout")
			return ""

		print("[0] fresh session")
		tool("editor.ui_act", {"action": "press", "target": "ChatNewButton"})
		time.sleep(2.0)

		chip = texts("ChatViewMode", 2)
		print("    view chip:", chip)
		check("view chip is visible", len(chip), 1)
		check("view chip shows the stored mode", (chip[0] if chip else "").lower(), "verbose")

		print("[1] model plans, reads a file, answers")
		send(PROMPT)
		status = wait_done("verbose turn")
		check("run completed", "Done" in status, True)

		print("[2] thinking and each tool step stay in the transcript")
		think = nodes("ThinkRow", 8)
		toggles = texts("ToolGroupToggle", 8)
		rows = nodes("ToolGroupRow", 8)
		bodies = texts("ToolGroupBody", 8)
		fades = nodes("ToolGroupFadeBottom", 8)
		print("    think rows:", len(think), "| tool rows:", len(rows))
		print("    group toggles:", toggles[:4], "| fades:", len(fades))
		if think:
			check("thinking is expanded", len(nodes("ThinkBody", 8)) >= 1, True)
		else:
			# The provider may answer without a reasoning channel; that is a
			# model behaviour, not a missing transcript row.
			print("    this model run emitted no reasoning channel")
		check("tool group exists", len(rows) >= 1 or len(toggles) >= 1, True)
		check("tool group starts expanded", "Collapse" in " ".join(toggles), True)
		check("tool rows are on screen, not behind a fade", len(rows) >= 1 and len(fades) == 0, True)
		check("the real tool payload is visible", "extends Node" in "\n".join(bodies), True)

		time.sleep(1.0)
		tool("editor.view", {"action": "screenshot", "space": "window", "save_to": "user://agent/chat-verbose.png"})
		time.sleep(1.5)
		src = _app_file("chat-verbose.png")
		if src.exists():
			shutil.copy2(src, shot_dir / "chat-verbose.png")
			print("    copied chat-verbose.png")
			if think:
				shutil.copy2(src, shot_dir / "chat-verbose-think.png")
				print("    copied chat-verbose-think.png")
		else:
			print("    missing screenshot")

		print("[3] the chip cycles modes and returns to Verbose")
		seen = []
		for _ in range(4):
			tool("editor.ui_act", {"action": "press", "target": "ChatViewMode"})
			time.sleep(0.8)
			seen.append(" ".join(texts("ChatViewMode", 2)).lower())
		print("    cycled:", seen)
		check("chip reached Compact", "compact" in seen, True)
		check("chip returned to Verbose", seen[-1] == "verbose", True)

	print("RESULT:", "PASS" if ok else "FAIL")
	return 0 if ok else 1


if __name__ == "__main__":
	raise SystemExit(main())
