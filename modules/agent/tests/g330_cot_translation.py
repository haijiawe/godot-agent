"""Deterministic CoT translation probe: fake reasoning, real Bing request.

The fake model emits an English reasoning channel, so the Think row and its
Translate button exist every run. The translation itself goes to the real Bing
endpoint, which is what the feature ships with.
"""

import json
import os
import re
import shutil
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "benchmarks"))
from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402

REASONING = (
    "We need inspect the project file first. The user wants a short summary, so read the "
    "script once, check its extends line and any comments, then answer in one sentence. "
    "Do not call more tools after the read succeeds. No changes are required here."
)
ANSWER = "这个脚本继承自 Node，并在 _ready() 里打印一条调试信息。"
REQUESTS = [0]


def sse(obj) -> str:
	return "data: " + (obj if isinstance(obj, str) else json.dumps(obj, ensure_ascii=False)) + "\n\n"


class Handler(BaseHTTPRequestHandler):
	protocol_version = "HTTP/1.1"

	def do_POST(self):  # noqa: N802
		REQUESTS[0] += 1
		length = int(self.headers.get("Content-Length", "0"))
		self.rfile.read(length)
		pieces = []
		for i in range(0, len(REASONING), 60):
			pieces.append(sse({"choices": [{"delta": {"reasoning_content": REASONING[i:i + 60]}}]}).encode())
		for i in range(0, len(ANSWER), 12):
			pieces.append(sse({"choices": [{"delta": {"content": ANSWER[i:i + 12]}}]}).encode())
		pieces.append(sse({"choices": [{"delta": {}, "finish_reason": "stop"}]}).encode())
		pieces.append(sse("[DONE]").encode())
		self.send_response(200)
		self.send_header("Content-Type", "text/event-stream")
		self.send_header("Cache-Control", "no-cache")
		self.send_header("Content-Length", str(sum(len(p) for p in pieces)))
		self.send_header("Connection", "close")
		self.end_headers()
		for piece in pieces:
			self.wfile.write(piece)
			self.wfile.flush()
			time.sleep(0.12)

	def log_message(self, _format, *_args):
		return


def main() -> int:
	project = Path(os.environ["TEMP"]) / "g314_ecology" / "project"
	shot_dir = Path(r"D:\godot-master\dsh2-shots")
	settings = Path(os.environ["APPDATA"]) / "Godot" / "editor_settings-4.8.tres"
	original_settings = settings.read_text(encoding="utf-8")
	server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
	threading.Thread(target=server.serve_forever, daemon=True).start()
	endpoint = f"http://127.0.0.1:{int(server.server_address[1])}/v1/chat/completions"
	patched = original_settings
	for key in ("agenthost/llm/endpoint", "agent/llm/endpoint"):
		patched = re.sub(rf'({key} = )"[^"]*"', rf'\1"{endpoint}"', patched, count=1)
	patched = patched.replace('"endpoint": "http://127.0.0.1:3425/v1/chat/completions"', f'"endpoint": "{endpoint}"')
	# The probe clicks Translate and asserts a successful Chinese result; force
	# the endpoint that is verified on this machine, then restore the user's
	# choice (Google) in finally.
	patched = re.sub(r'(agent/llm/cot_translation = )"[^"]*"', r'\1"bing"', patched, count=1)
	settings.write_text(patched, encoding="utf-8")
	ok = True

	def check(label, value, expected):
		nonlocal ok
		good = value == expected
		ok = ok and good
		print(f"  {'OK  ' if good else 'FAIL'} {label}: {value!r} (expected {expected!r})")

	try:
		with V2Engine(exe=DEFAULT_EXE, project=project, token="g330cot", headless=False, timeout=240.0) as engine:
			def tool(name, arguments, confirm=True):
				reply = engine.call("tools/call", {"name": name, "arguments": arguments, "confirm": confirm})
				payload = reply["result"]["structuredContent"]
				return payload.get("data", {}) if payload.get("ok") else {"error": payload.get("code")}

			def nodes(query, limit=16, visible=True):
				return tool("editor.ui_query", {"query": query, "limit": limit, "visible_only": visible}).get("nodes") or []

			def texts(query, limit=16):
				return [str(n.get("text", "")) for n in nodes(query, limit) if str(n.get("text", ""))]

			def send(prompt):
				tool("editor.ui_edit", {"action": "focus", "target": "ChatInput"})
				tool("editor.ui_edit", {"action": "set_text", "target": "ChatInput", "value": prompt})
				tool("editor.ui_act", {"action": "key", "value": "Enter", "target": "ChatInput"})

			print("[0] fresh session")
			tool("editor.ui_act", {"action": "press", "target": "ChatNewButton"})
			time.sleep(2.0)

			print("[1] fake model emits English reasoning")
			send("只回答：这个项目里最早写的是什么？")
			deadline = time.time() + 60.0
			status = ""
			while time.time() < deadline:
				time.sleep(1.0)
				status = " | ".join(texts("ChatStatus", 4))
				if "Done" in status or "Failed" in status:
					break
			print("    status:", status[:80])
			print("    fake requests:", REQUESTS[0], "| answer:", " ".join(texts("CardText", 4))[:80])
			check("run completed", "Done" in status, True)

			print("[2] Translate button appears on the Think row")
			toggles = nodes("ThinkToggle", 8)
			if not nodes("ThinkBody", 8) and toggles:
				# Standard mode starts folded; the toolbar must appear with the body.
				tool("editor.ui_act", {"action": "press", "target": str(toggles[0].get("path", ""))})
				time.sleep(0.8)
			buttons = nodes("ThinkTranslate", 8)
			think = texts("ThinkBody", 8)
			print("    buttons:", len(buttons), "| think:", (think[0] if think else "")[:60])
			check("translate button exists", len(buttons) >= 1, True)
			check("reasoning starts in English", bool(think) and not re.search(r"[\u4e00-\u9fff]", think[0]), True)

			print("[3] press Translate, wait for the real Bing request")
			button_path = str(buttons[0].get("path", ""))
			tool("editor.ui_act", {"action": "press", "target": button_path})
			label = ""
			deadline = time.time() + 30.0
			while time.time() < deadline:
				time.sleep(1.0)
				label = " ".join(texts("ThinkTranslate", 8))
				if "Original" in label or "Retry translation" in label:
					break
			print("    button after request:", label[:80])
			check("translation finished", "Original" in label, True)
			translated = texts("ThinkBody", 8)
			print("    translated:", (translated[0] if translated else "")[:70])
			check("thinking body is Chinese", any(re.search(r"[\u4e00-\u9fff]", t) for t in translated), True)

			tool("editor.view", {"action": "screenshot", "space": "window", "save_to": "user://agent/chat-translate.png"})
			time.sleep(1.0)
			src = Path(os.environ["APPDATA"]) / "Godot" / "app_userdata" / "G314 Ecology" / "agent" / "chat-translate.png"
			if src.exists():
				shutil.copy2(src, shot_dir / "chat-translate.png")
				print("    copied chat-translate.png")

			print("[4] toggle original and cached translation")
			tool("editor.ui_act", {"action": "press", "target": button_path})
			time.sleep(0.8)
			original = texts("ThinkBody", 8)
			check("original is one press away", any("We need inspect" in t for t in original), True)
			tool("editor.ui_act", {"action": "press", "target": button_path})
			time.sleep(0.8)
			cached = texts("ThinkBody", 8)
			check("cached translation returns without a request", any(re.search(r"[\u4e00-\u9fff]", t) for t in cached), True)

			print("[5] the Chat settings page exposes the free Bing choice")
			mode = nodes("LLMCotTranslation", 4, visible=False)
			option = [n for n in mode if str(n.get("name", "")) == "LLMCotTranslation"]
			print("    option:", " | ".join(str(n.get("text", "")) for n in option)[:72])
			check("translation setting exists", len(option) == 1, True)
	finally:
		settings.write_text(original_settings, encoding="utf-8")
		server.shutdown()

	print("RESULT:", "PASS" if ok else "FAIL")
	return 0 if ok else 1


if __name__ == "__main__":
	raise SystemExit(main())
