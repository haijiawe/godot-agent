"""G327: a message typed during a run queues up, and stopping keeps the half answer.

The editor's live endpoint returns whole answers, so there is nothing to keep at
stop time and nothing to queue against. This probe therefore runs a deliberately
slow SSE server and repoints the editor's LLM endpoint at it for the duration,
restoring the user's setting afterwards.
"""

import json
import os
import re
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "benchmarks"))
from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402

SCENE_ANSWER = (
    "Godot 的场景树是节点组成的层级结构，每个场景从一个根节点开始，"
    "下面可以挂载子节点，子节点继续拥有自己的子节点，形成树状组织。"
    "节点是功能的最小单位，例如精灵、碰撞体、摄像机、按钮、计时器和音频播放器，"
    "都通过不同类型体现职责。父节点负责组织并变换子节点，子节点通常只处理自身行为。"
    "场景可以保存为 tscn 文件，并作为可复用资源实例化到其他场景中，"
    "实例化后还能覆盖属性、替换素材与增加局部节点。运行时 Godot 会按场景树"
    "从根到叶组织可视化内容，按树结构执行进入树、初始化、处理帧和退出树等生命周期回调。"
    "节点之间可以通过路径访问，也常用信号做解耦通信。"
    "由于子节点发出信号、父节点或其他节点监听并响应，编辑器的场景树决定显示顺序、"
    "变换继承、输入和碰撞传播，也是用户划定和修改项目结构的主要入口。"
    "因此游戏里的所有对象几乎都以节点形式存在，编辑器面板本身也大量依赖同样的节点模型。"
)


def _sse(payload) -> str:
    body = payload if isinstance(payload, str) else json.dumps(payload, ensure_ascii=False)
    return f"data: {body}\n\n"


REQUESTS = [0]


class SlowChatHandler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def do_POST(self) -> None:  # noqa: N802
        REQUESTS[0] += 1
        length = int(self.headers.get("Content-Length", "0"))
        raw = self.rfile.read(length)
        try:
            body = json.loads(raw.decode("utf-8"))
        except json.JSONDecodeError:
            body = {}
        last_user = ""
        for message in body.get("messages", []):
            if message.get("role") == "user":
                last_user = str(message.get("content", ""))
        if "只回答数字" in last_user:
            pieces = ["99"]
        elif "场景树" in last_user:
            pieces = [SCENE_ANSWER[i : i + 24] for i in range(0, len(SCENE_ANSWER), 24)]
        else:
            text = (
                "这个项目里目前只有一个场景，它的路径是 res://scenes/ui.tscn，"
                "同时也是项目的主场景，当前正处于打开状态。场景根节点是 UI，"
                "下面挂着若干面板与容器节点，负责标题、日志和底部工具栏的排布。"
                "这个场景没有运行时脚本，主要是编辑器界面的静态骨架，"
                "外部资源通过主题与字体配置注入，其他场景可以实例化它复用布局。"
            )
            pieces = [text[i : i + 10] for i in range(0, len(text), 10)]
        payloads = [_sse({"choices": [{"delta": {"content": piece}}]}).encode("utf-8") for piece in pieces]
        payloads.append(_sse({"choices": [{"delta": {}, "finish_reason": "stop"}]}).encode("utf-8"))
        payloads.append(_sse({"choices": [], "usage": {"prompt_tokens": 30, "completion_tokens": 40}}).encode("utf-8"))
        payloads.append(_sse("[DONE]").encode("utf-8"))
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Cache-Control", "no-cache")
        self.send_header("Content-Length", str(sum(len(p) for p in payloads)))
        self.send_header("Connection", "close")
        self.end_headers()
        try:
            for payload in payloads[:-3]:
                self.wfile.write(payload)
                self.wfile.flush()
                time.sleep(0.5)
            for payload in payloads[-3:]:
                self.wfile.write(payload)
            self.wfile.flush()
        except (BrokenPipeError, ConnectionResetError, ConnectionAbortedError):
            return

    def log_message(self, _format: str, *_args) -> None:
        return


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
    original_settings = settings.read_text(encoding="utf-8")
    server = ThreadingHTTPServer(("127.0.0.1", 0), SlowChatHandler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    endpoint = f"http://127.0.0.1:{int(server.server_address[1])}/v1/chat/completions"
    patched = original_settings
    for key in ("agenthost/llm/endpoint", "agent/llm/endpoint"):
        patched = re.sub(rf'({key} = )"[^"]*"', rf'\1"{endpoint}"', patched, count=1)
    patched = patched.replace('"endpoint": "http://127.0.0.1:3425/v1/chat/completions"', f'"endpoint": "{endpoint}"')
    settings.write_text(patched, encoding="utf-8")
    ok = True

    def check(label, value, expected):
        nonlocal ok
        good = value == expected
        ok = ok and good
        print(f"  {'OK  ' if good else 'FAIL'} {label}: {value!r} (expected {expected!r})")

    try:
        with V2Engine(exe=DEFAULT_EXE, project=project, token="g327queue", headless=False, timeout=300.0) as engine:
            def tool(name, arguments, confirm=True):
                reply = engine.call("tools/call", {"name": name, "arguments": arguments, "confirm": confirm})
                payload = reply["result"]["structuredContent"]
                return payload.get("data", {}) if payload.get("ok") else {"error": payload.get("code")}

            def nodes(query, limit=20, visible=True):
                return tool("editor.ui_query", {"query": query, "limit": limit, "visible_only": visible}).get("nodes") or []

            def texts(query, limit=20):
                return [str(n.get("text", "")) for n in nodes(query, limit) if str(n.get("text", ""))]

            def send(prompt):
                typed = tool("editor.ui_edit", {"action": "set_text", "target": "ChatInput", "value": prompt})
                assert str(typed.get("text", "")) == prompt, "prompt did not take"
                time.sleep(0.2)
                tool("editor.ui_act", {"action": "press", "target": "ChatSend"})

            def wait_status(predicate, label, timeout=60.0):
                deadline = time.time() + timeout
                while time.time() < deadline:
                    time.sleep(0.5)
                    status = " | ".join(texts("ChatStatus", 4))
                    if predicate(status):
                        print(f"    {label}: {status[:100]}")
                        return status
                print(f"    {label}: timeout")
                return ""

            tool("editor.ui_act", {"action": "press", "target": "ChatNewButton"})
            time.sleep(2.0)

            print("[1] a message typed during a run is queued")
            send("介绍一下这个项目的场景。")
            wait_status(lambda s: "Streaming" in s, "turn 1 streaming")
            send("只回答数字：99")
            time.sleep(0.8)
            queued_rows = nodes("QueuedRow", 8)
            queued_text = texts("QueuedText", 8)
            status = " | ".join(texts("ChatStatus", 4))
            print("    queued rows:", [n.get("name") for n in queued_rows], "text:", queued_text[:2])
            print("    status:", status[:110])
            check("queued row is visible", len(queued_rows) >= 1, True)
            check("queued row carries the typed ask", bool(queued_text and "99" in queued_text[0]), True)
            check("status says queued", ("queued" in status.lower() or "next step" in status.lower()), True)

            tool("editor.view", {"action": "screenshot", "space": "window", "save_to": "user://agent/chat-queue.png"})
            time.sleep(1.0)
            shot = _app_file("chat-queue.png")
            if shot.exists():
                (shot_dir / "chat-queue.png").write_bytes(shot.read_bytes())
                print(f"    copied: chat-queue.png {shot.stat().st_size} bytes")

            print("[1b] edit pulls the ask back into the composer and re-queues it")
            tool("editor.ui_act", {"action": "press", "target": "QueuedEdit"})
            time.sleep(0.5)
            check("edit removes the queued row", len(nodes("QueuedRow", 4)) == 0, True)
            # Do not retype: Send only queues if Edit really put the ask back.
            tool("editor.ui_act", {"action": "press", "target": "ChatSend"})
            time.sleep(0.6)
            check("edited ask is queued again", len(nodes("QueuedRow", 4)) >= 1, True)

            print("[2] the queue flushes when the run settles")
            wait_status(lambda s: "Done" in s or "Failed" in s, "turn 1 settled")
            deadline = time.time() + 60.0
            answered = ""
            while time.time() < deadline:
                time.sleep(0.5)
                hit = [t for t in texts("CardText", 30) if "99" in t]
                if hit:
                    answered = hit[0]
                    break
            check("the queued ask was answered", bool(answered), True)
            deadline = time.time() + 20.0
            while time.time() < deadline and nodes("QueuedRow", 4):
                time.sleep(0.5)
            check("queued row left the transcript", len(nodes("QueuedRow", 4)) == 0, True)
            wait_status(lambda s: "Done" in s or "Idle" in s, "queued turn settled", timeout=30.0)

            print("[3] stopping a streaming answer keeps the partial reply")
            tool("editor.ui_act", {"action": "press", "target": "ChatNewButton"})
            time.sleep(1.5)
            check("a fresh chat starts empty", len(texts("CardText", 20)) == 0, True)
            send("请用三百字介绍 Godot 的场景树结构，不要调用任何工具。")
            wait_status(lambda s: "Streaming" in s, "stop turn streaming")
            deadline = time.time() + 40.0
            partial = ""
            while time.time() < deadline:
                time.sleep(0.2)
                live = texts("CardStream", 10)
                partial = max(live, key=len) if live else ""
                if len(partial) > 40:
                    break
            print("    partial length before stop:", len(partial))
            check("answer had begun before the stop", len(partial) > 40, True)
            press = tool("editor.ui_act", {"action": "press", "target": "ChatCancel"})
            print("    cancel press:", {k: press.get(k) for k in ("applied", "pressed", "error")})
            time.sleep(1.0)
            stopped = nodes("CardStopped", 8)
            check("partial answer is marked stopped", len(stopped) >= 1, True)
            check("stopped footer explains the cut", bool(stopped and "partial" in str(stopped[0].get("text", "")).lower()), True)
            kept = [t for t in texts("CardText", 30) if len(t) > 40]
            check("partial answer text stayed in the transcript", len(kept) >= 1, True)

            tool("editor.view", {"action": "screenshot", "space": "window", "save_to": "user://agent/chat-stopped.png"})
            time.sleep(1.0)
            shot2 = _app_file("chat-stopped.png")
            if shot2.exists():
                (shot_dir / "chat-stopped.png").write_bytes(shot2.read_bytes())
                print(f"    copied: chat-stopped.png {shot2.stat().st_size} bytes")
    finally:
        settings.write_text(original_settings, encoding="utf-8")
        server.shutdown()
        server.server_close()

    print("RESULT:", "PASS" if ok else "FAIL", "| fake server requests:", REQUESTS[0])
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
