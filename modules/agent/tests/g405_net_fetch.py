#!/usr/bin/env python3
"""G405: `net.fetch` against a real HTTP server plus a real TLS host.

The local server is a real `http.server` on a loopback port; nothing is mocked:

  * `/doc` returns HTML with `<script>`/`<style>` bodies, block tags, a nested
    link, an image, and entities — the extracted text must keep the prose and
    drop the markup and script source;
  * `/redirect` answers 302 to `/doc`, `/loop` redirects to itself forever;
  * `/json` returns `application/json`;
  * `/missing` returns 404 so the HTTP error path is exercised;
  * `/big` returns more text than `max_chars`.

The capability bit is checked too: `net.read` must be granted from the write
tier up and absent in a strict read-only session, so a read-only run cannot send
project content out.
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")
TOKEN = "g405-net-token"
PROJECT_NAME = "g405-net"

PROJECT_GODOT = """config_version=5

[application]

config/name="g405-net"
config/features=PackedStringArray("4.8")
"""

DOC_HTML = """<!DOCTYPE html>
<html><head><title>Godot Docs</title>
<style>.hidden { display: none; }</style>
<script>var SECRET_SCRIPT_MARK = "should not appear";</script>
</head>
<body>
<h1>SceneTree</h1>
<p>Manages the scene tree and the main loop. Use <code>get_nodes_in_group()</code> to find nodes.</p>
<div class="note">R&amp;D note &mdash; &quot;quoted&quot; &lt;tag&gt; &nbsp;end</div>
<ul><li>first item</li><li>second item</li></ul>
<img src="x.png" alt="ignored">
<!-- COMMENT_MARK -->
<pre>var tree = get_tree()</pre>
</body></html>
"""


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *args):  # keep the probe output readable
        return

    def _send(self, status: int, body: bytes, content_type: str, extra: dict | None = None) -> None:
        self.send_response(status)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(body)))
        for key, value in (extra or {}).items():
            self.send_header(key, value)
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):  # noqa: N802 - BaseHTTPRequestHandler API
        path = self.path.split("?")[0]
        if path == "/doc":
            self._send(200, DOC_HTML.encode("utf-8"), "text/html; charset=utf-8")
        elif path == "/redirect":
            self._send(302, b"", "text/html", {"Location": "/doc"})
        elif path == "/loop":
            self._send(302, b"", "text/html", {"Location": "/loop"})
        elif path == "/json":
            self._send(200, json.dumps({"name": "hero", "hp": 12}).encode("utf-8"), "application/json")
        elif path == "/big":
            self._send(200, ("LINE_MARK " * 4000).encode("utf-8"), "text/plain")
        else:
            self._send(404, b"<html><body>NOPE_MARK</body></html>", "text/html")


def _free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
        sock.bind(("127.0.0.1", 0))
        return int(sock.getsockname()[1])


def _connect(port: int, timeout: float = 60.0) -> socket.socket:
    deadline = time.time() + timeout
    last: Exception | None = None
    while time.time() < deadline:
        try:
            sock = socket.create_connection(("127.0.0.1", port), timeout=2.0)
            sock.settimeout(120.0)
            return sock
        except OSError as exc:  # noqa: PERF203
            last = exc
            time.sleep(0.25)
    raise RuntimeError(f"cannot connect to external bridge: {last}")


class Client:
    def __init__(self, sock: socket.socket) -> None:
        self.file = sock.makefile("rwb")
        self.next_id = 1

    def call(self, method: str, params: dict | None = None) -> dict:
        request: dict = {"jsonrpc": "2.0", "method": method, "id": self.next_id}
        self.next_id += 1
        if params is not None:
            request["params"] = params
        self.file.write((json.dumps(request, ensure_ascii=False) + "\n").encode("utf-8"))
        self.file.flush()
        line = self.file.readline()
        if not line:
            raise RuntimeError("bridge closed the connection")
        return json.loads(line.decode("utf-8"))


def _structured(reply: dict) -> dict:
    if "error" in reply:
        raise RuntimeError(f"bridge error: {reply['error']}")
    return reply.get("result", {}).get("structuredContent", {})


def _wait_listen(log_path: Path, proc: subprocess.Popen, timeout: float = 90.0) -> None:
    deadline = time.time() + timeout
    while time.time() < deadline:
        if proc.poll() is not None:
            raise RuntimeError(log_path.read_text(encoding="utf-8", errors="replace")[-4000:])
        if "AGENT_EXTERNAL_LISTENING" in log_path.read_text(encoding="utf-8", errors="replace"):
            return
        time.sleep(0.1)
    raise RuntimeError("external bridge did not start")


def run(exe: Path, keep: bool, timeout: float) -> int:
    http_port = _free_port()
    server = ThreadingHTTPServer(("127.0.0.1", http_port), Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()

    port = _free_port()
    tmp = Path(tempfile.mkdtemp(prefix="g405-net-"))
    project = tmp / "project"
    project.mkdir(parents=True)
    (project / "project.godot").write_text(PROJECT_GODOT, encoding="utf-8")
    appdata = os.environ.get("APPDATA")
    user_dir = Path(appdata) / "Godot" / "app_userdata" / PROJECT_NAME if appdata else None
    if user_dir is not None:
        shutil.rmtree(user_dir, ignore_errors=True)

    log_path = tmp / "g405.log"
    checks: list[tuple[str, bool, str]] = []
    base = f"http://127.0.0.1:{http_port}"

    def check(name: str, condition: bool, detail: object = "") -> None:
        checks.append((name, bool(condition), str(detail)))

    log = log_path.open("w", encoding="utf-8")
    proc = subprocess.Popen(
        [
            str(exe),
            "--editor",
            "--headless",
            "--path",
            str(project),
            f"--agent-external-port={port}",
            f"--agent-external-token={TOKEN}",
            "--agent-full",
        ],
        cwd=project,
        stdout=log,
        stderr=subprocess.STDOUT,
        text=True,
    )
    client: Client | None = None
    try:
        _wait_listen(log_path, proc, timeout)
        client = Client(_connect(port))
        client.call("initialize", {"protocolVersion": "2025-06-18", "token": TOKEN})

        tools = client.call("tools/list", {}).get("result", {}).get("tools", [])
        names = {str(tool.get("name", "")) for tool in tools}
        check("net.fetch registered", "net.fetch" in names, len(names))

        doc = _structured(client.call("tools/call", {"name": "net.fetch", "arguments": {"url": f"{base}/doc"}}))
        text = str(doc.get("data", {}).get("text", ""))
        check("doc ok", doc.get("ok") is True, doc.get("message"))
        check("doc status", doc.get("data", {}).get("status") == 200, doc.get("data", {}).get("status"))
        check("keeps prose", "Manages the scene tree" in text, text[:200])
        check("keeps heading text", "SceneTree" in text, text[:200])
        check("drops script body", "SECRET_SCRIPT_MARK" not in text, text[:400])
        check("drops style body", "display: none" not in text, text[:400])
        check("drops comments", "COMMENT_MARK" not in text, text[:400])
        check("drops tags", "<p>" not in text and "<li>" not in text, text[:400])
        check("decodes entities", 'R&D note — "quoted" <tag>' in text, text[:400])
        check("keeps code text", "get_nodes_in_group()" in text and "var tree = get_tree()" in text, text[:600])
        check("list items separated", "first item" in text and "second item" in text, text[:600])

        redirect = _structured(client.call("tools/call", {"name": "net.fetch", "arguments": {"url": f"{base}/redirect"}}))
        check("redirect followed", redirect.get("ok") is True, redirect.get("message"))
        check("redirect final url", str(redirect.get("data", {}).get("final_url", "")).endswith("/doc"), redirect.get("data", {}).get("final_url"))
        check("redirect count", redirect.get("data", {}).get("redirects") == 1, redirect.get("data", {}).get("redirects"))

        loop = _structured(client.call("tools/call", {"name": "net.fetch", "arguments": {"url": f"{base}/loop"}}))
        check("redirect loop refused", loop.get("ok") is False and loop.get("code") == "net_redirect_limit", loop)

        payload = _structured(client.call("tools/call", {"name": "net.fetch", "arguments": {"url": f"{base}/json", "format": "json"}}))
        parsed = json.loads(str(payload.get("data", {}).get("text", "{}")))
        check("json passthrough", parsed.get("name") == "hero" and parsed.get("hp") == 12, parsed)
        check("json content type", "application/json" in str(payload.get("data", {}).get("content_type", "")), payload.get("data", {}).get("content_type"))

        missing = _structured(client.call("tools/call", {"name": "net.fetch", "arguments": {"url": f"{base}/missing"}}))
        check("404 is an error", missing.get("ok") is False and missing.get("code") == "net_http_error", missing)
        check("404 keeps status", missing.get("data", {}).get("status") == 404, missing.get("data"))

        big = _structured(client.call("tools/call", {"name": "net.fetch", "arguments": {"url": f"{base}/big", "max_chars": 1000}}))
        big_text = str(big.get("data", {}).get("text", ""))
        check("max_chars honoured", len(big_text) < 1300, len(big_text))
        check("truncation marked", "[truncated]" in big_text, big_text[-40:])
        check("truncation warned", any("truncated" in str(item) for item in big.get("warnings", [])), big.get("warnings"))

        bad = _structured(client.call("tools/call", {"name": "net.fetch", "arguments": {"url": "file:///etc/passwd"}}))
        check("non-http scheme refused", bad.get("ok") is False and bad.get("code") == "net_invalid_url", bad)
        empty = _structured(client.call("tools/call", {"name": "net.fetch", "arguments": {}}))
        check("missing url rejected", empty.get("ok") is False and empty.get("code") == "invalid_params", empty)

        # Real TLS: a loopback server proves the client, this proves the https path.
        try:
            live = _structured(
                client.call("tools/call", {"name": "net.fetch", "arguments": {"url": "https://example.com/", "max_chars": 2000, "timeout_sec": 20}})
            )
            live_text = str(live.get("data", {}).get("text", ""))
            check("https fetch ok", live.get("ok") is True, live.get("message"))
            check("https text extracted", "Example Domain" in live_text, live_text[:160])
        except RuntimeError as exc:
            check("https fetch ok", False, f"transport error: {exc}")

        readonly = client.call("tools/call", {"name": "workspace.read", "arguments": {"path": "project.godot", "mode": "file", "limit": 50}})
        check("workspace.read still works", bool(_structured(readonly).get("ok")), readonly)
    finally:
        if client is not None:
            client.file.close()
        if proc.poll() is None:
            if os.name == "nt":
                subprocess.run(["taskkill", "/T", "/F", "/PID", str(proc.pid)], capture_output=True, text=True)
            else:
                proc.kill()
        try:
            proc.wait(timeout=15)
        except subprocess.TimeoutExpired:
            proc.kill()
        log.close()
        server.shutdown()
        server.server_close()

    # Second launch, strict read-only tier: network egress must not be offered at
    # all, otherwise a read-only run could still post project content outward.
    ro_port = _free_port()
    ro_dir = tmp / "readonly"
    ro_dir.mkdir(parents=True, exist_ok=True)
    (ro_dir / "project.godot").write_text(PROJECT_GODOT, encoding="utf-8")
    ro_log_path = tmp / "g405-readonly.log"
    ro_log = ro_log_path.open("w", encoding="utf-8")
    ro_proc = subprocess.Popen(
        [
            str(exe),
            "--editor",
            "--headless",
            "--path",
            str(ro_dir),
            f"--agent-external-port={ro_port}",
            f"--agent-external-token={TOKEN}",
            "--agent-read-only",
        ],
        cwd=ro_dir,
        stdout=ro_log,
        stderr=subprocess.STDOUT,
        text=True,
    )
    ro_client: Client | None = None
    try:
        _wait_listen(ro_log_path, ro_proc, timeout)
        ro_client = Client(_connect(ro_port))
        ro_client.call("initialize", {"protocolVersion": "2025-06-18", "token": TOKEN})
        ro_tools = {str(tool.get("name", "")) for tool in ro_client.call("tools/list", {}).get("result", {}).get("tools", [])}
        check("read_only hides net.fetch", "net.fetch" not in ro_tools, len(ro_tools))
        check("read_only keeps workspace.read", "workspace.read" in ro_tools, len(ro_tools))
        denied = _structured(ro_client.call("tools/call", {"name": "net.fetch", "arguments": {"url": f"{base}/doc"}}))
        check("read_only call denied", denied.get("ok") is False and denied.get("code") == "not_visible", denied)
    finally:
        if ro_client is not None:
            ro_client.file.close()
        if ro_proc.poll() is None:
            if os.name == "nt":
                subprocess.run(["taskkill", "/T", "/F", "/PID", str(ro_proc.pid)], capture_output=True, text=True)
            else:
                ro_proc.kill()
        try:
            ro_proc.wait(timeout=15)
        except subprocess.TimeoutExpired:
            ro_proc.kill()
        ro_log.close()

    failed = 0
    for name, ok, detail in checks:
        if ok:
            print("G405_PASS=", name)
        else:
            failed += 1
            print("G405_FAIL=", name, " ", str(detail)[:400])
    print(f"G405_TOTAL={len(checks)} G405_FAILED={failed}")
    print(f"G405_LOG={log_path}")
    if failed == 0 and not keep:
        shutil.rmtree(tmp, ignore_errors=True)
        if user_dir is not None:
            shutil.rmtree(user_dir, ignore_errors=True)
    return 1 if failed else 0


def main() -> int:
    parser = argparse.ArgumentParser(description="G405 net.fetch probe")
    parser.add_argument("--exe", default=str(DEFAULT_EXE))
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=180.0)
    args = parser.parse_args()
    return run(Path(args.exe), args.keep, args.timeout)


if __name__ == "__main__":
    sys.exit(main())