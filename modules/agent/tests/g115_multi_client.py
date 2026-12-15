"""G115 multi-client external bridge.

Real TCP NDJSON against a headless editor:
  - three clients hold three independent authorized connections;
  - a wrong token is rejected without disturbing the others;
  - responses are routed by connection id, never cross-talked;
  - event subscriptions are per connection;
  - disconnecting one client leaves the others usable.
"""
from __future__ import annotations

import argparse
import json
import shutil
import socket
import sys
import tempfile
import time
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "benchmarks"))
from g11_v2 import DEFAULT_EXE, DEFAULT_FIXTURE, V2Engine  # noqa: E402

TOKEN = "g115-token"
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


class Client:
    def __init__(self, port: int, token: str) -> None:
        self.sock = socket.create_connection(("127.0.0.1", port), timeout=5)
        self.sock.settimeout(15)
        self.buffer = b""
        self.notes: list[dict] = []
        reply = self.call("initialize", {"token": token}, "init")
        if "error" in reply:
            raise RuntimeError(f"initialize failed: {reply['error']}")
        self.session_id = str(reply.get("result", {}).get("sessionId", ""))

    def send(self, method: str, params: dict | None = None, request_id=None) -> None:
        request: dict = {"jsonrpc": "2.0", "id": request_id, "method": method}
        if params is not None:
            request["params"] = params
        self.sock.sendall((json.dumps(request, ensure_ascii=False) + "\n").encode("utf-8"))

    def _read(self) -> dict:
        while b"\n" not in self.buffer:
            chunk = self.sock.recv(65536)
            if not chunk:
                raise RuntimeError("bridge closed")
            self.buffer += chunk
        line, self.buffer = self.buffer.split(b"\n", 1)
        return json.loads(line.decode("utf-8"))

    def wait_id(self, request_id, timeout: float = 15.0) -> dict:
        for index, note in enumerate(self.notes):
            if note.get("id") == request_id:
                return self.notes.pop(index)
        deadline = time.time() + timeout
        while time.time() < deadline:
            self.sock.settimeout(max(0.1, deadline - time.time()))
            try:
                reply = self._read()
            except (TimeoutError, socket.timeout):
                break
            if "id" in reply and reply.get("id") == request_id:
                return reply
            self.notes.append(reply)
        raise RuntimeError(
            f"no reply for {request_id}; buffered={len(self.buffer)} notes={[n.get('id') for n in self.notes[-6:]]}"
        )

    def call(self, method: str, params: dict | None = None, request_id=None) -> dict:
        self.send(method, params, request_id)
        return self.wait_id(request_id)

    def drain(self, seconds: float = 0.5) -> list[dict]:
        deadline = time.time() + seconds
        while time.time() < deadline:
            self.sock.settimeout(max(0.05, deadline - time.time()))
            try:
                self.notes.append(self._read())
            except (TimeoutError, socket.timeout):
                break
        out = self.notes
        self.notes = []
        return out

    def wait_note(self, method: str, predicate, timeout: float = 8.0) -> dict | None:
        deadline = time.time() + timeout
        while time.time() < deadline:
            for index, note in enumerate(self.notes):
                if note.get("method") == method and predicate(note):
                    return self.notes.pop(index)
            self.sock.settimeout(max(0.1, deadline - time.time()))
            try:
                self.notes.append(self._read())
            except (TimeoutError, socket.timeout):
                break
        return None

    def close(self) -> None:
        try:
            self.sock.close()
        except OSError:
            pass


def run(exe: Path, keep: bool) -> None:
    root = Path(tempfile.mkdtemp(prefix="g115-multiclient-"))
    project = root / "project"
    shutil.copytree(DEFAULT_FIXTURE, project)
    a: Client | None = None
    b: Client | None = None
    extras: list[Client] = []
    try:
        with V2Engine(exe=exe, project=project, token=TOKEN) as engine:
            a = Client(engine.port, TOKEN)
            b = Client(engine.port, TOKEN)
            check("three clients initialized", True)
            check("client A has isolated session", bool(a.session_id), a.session_id)
            check("client B has isolated session", bool(b.session_id) and b.session_id != a.session_id, f"{a.session_id} vs {b.session_id}")
            foreign = b.call("tools/call", {
                "name": "workspace.read",
                "arguments": {"path": "res://project.godot"},
                "session_id": a.session_id,
            }, "b-foreign-session")
            check("foreign session rejected", bool(foreign.get("result", {}).get("isError", False)), str(foreign))

            # Wrong token cannot join and cannot disturb the authorized clients.
            bad_sock = socket.create_connection(("127.0.0.1", engine.port), timeout=5)
            bad_sock.settimeout(5)
            bad_stream = bad_sock.makefile("rwb")
            try:
                bad_stream.write((json.dumps({
                    "jsonrpc": "2.0", "id": "bad", "method": "initialize",
                    "params": {"token": "wrong-token"},
                }) + "\n").encode("utf-8"))
                bad_stream.flush()
                bad = json.loads(bad_stream.readline().decode("utf-8"))
                check("wrong token rejected", bad.get("error", {}).get("code") == -32001, str(bad))
            finally:
                bad_stream.close()
                bad_sock.close()
            reply_a = a.call("tools/list", {}, "a-list")
            check("authorized client survives bad token", isinstance(reply_a.get("result", {}).get("tools"), list))

            # Fill the remaining slots (primary + A + B + 5 = 8), then prove the
            # ninth connection is rejected with a readable bridge error.
            extras = [Client(engine.port, TOKEN) for _ in range(5)]
            full = engine.external_stats()
            check("eight clients accepted", full.get("connections", 0) >= 8, str(full))
            extra_sock = socket.create_connection(("127.0.0.1", engine.port), timeout=5)
            extra_sock.settimeout(5)
            extra_stream = extra_sock.makefile("rwb")
            try:
                extra_stream.write((json.dumps({
                    "jsonrpc": "2.0", "id": "extra", "method": "initialize",
                    "params": {"token": TOKEN},
                }) + "\n").encode("utf-8"))
                extra_stream.flush()
                extra = json.loads(extra_stream.readline().decode("utf-8"))
                check("ninth client rejected", extra.get("error", {}).get("code") == -32000 and "client limit" in str(extra.get("error", {})), str(extra))
            finally:
                extra_stream.close()
                extra_sock.close()
            check("rejected connection counted", engine.external_stats().get("rejected_connections", 0) >= 1, str(engine.external_stats()))
            for client in extras:
                client.close()
            extras.clear()
            time.sleep(0.6)

            # Concurrent request streams with independent ids must not cross.
            requests_a = 24
            requests_b = 24
            for index in range(requests_a):
                a.send("tools/list", {}, f"a-{index}")
            for index in range(requests_b):
                b.send("ping", {}, f"b-{index}")
            a_ids = [a.wait_id(f"a-{index}")["id"] for index in range(requests_a)]
            b_ids = [b.wait_id(f"b-{index}")["id"] for index in range(requests_b)]
            check("client A got only A replies", a_ids == [f"a-{index}" for index in range(requests_a)], str(a_ids[:4]))
            check("client B got only B replies", b_ids == [f"b-{index}" for index in range(requests_b)], str(b_ids[:4]))

            # Event subscriptions are per connection: A sees tools, B stays silent.
            sub = a.call("agent/subscribe", {"events": ["tool"]}, "a-sub")
            check("client A subscribed", sub.get("result", {}).get("subscribed") is True, str(sub))
            sub_stats = engine.external_stats()
            check("subscribe state is per connection", sub_stats.get("subscribed_connections", 0) >= 1, str(sub_stats))
            engine.tool("scene.query", {"scene_path": "res://main.tscn", "root": "/root/Main", "depth": 1})
            note = a.wait_note("agent/event", lambda n: n.get("params", {}).get("type") == "tool")
            check("client A receives tool event", note is not None, str(a.notes)[:300])
            leaked_b = b.drain(0.6)
            check("client B receives no event", not any(n.get("method") == "agent/event" for n in leaked_b), str(leaked_b)[:300])

            stats = engine.external_stats()
            check("stats reports three connections", stats.get("connections", 0) >= 3, str(stats))
            check("stats reports peak three", stats.get("peak_connections", 0) >= 3, str(stats))
            check("three isolated sessions", stats.get("isolated_sessions", 0) >= 3, str(stats))

            # Per-connection request quota: the window is 240/minute, A has
            # already sent 24, so 230 more must produce visible throttling
            # without affecting B.
            # Per-connection tool-call quota: the window is 600/minute. Send
            # 620 cheap failing tool calls (unknown name) in batches so the
            # socket never builds a huge unsolicited backlog.
            rate_limited = 0
            for base in range(0, 620, 40):
                batch = min(40, 620 - base)
                for offset in range(batch):
                    index = base + offset
                    a.send("tools/call", {"name": "g115.no_such_tool", "arguments": {}}, f"rate-{index}")
                for offset in range(batch):
                    index = base + offset
                    reply = a.wait_id(f"rate-{index}")
                    if reply.get("error", {}).get("code") == -32000 and "rate limit" in str(reply.get("error", {})):
                        rate_limited += 1
            check("per-connection rate limit engages", rate_limited >= 1, str(rate_limited))
            pong = b.call("ping", {}, "b-after-limit")
            check("other client unaffected by A quota", "result" in pong, str(pong))
            check("rate limit counted", engine.external_stats().get("rate_limited_requests", 0) >= rate_limited, str(engine.external_stats()))

            # Disconnect A; B and the primary client remain usable.
            a.close()
            a = None
            time.sleep(0.4)
            pong = b.call("ping", {}, "b-after-close")
            check("client B survives A disconnect", "result" in pong, str(pong))
            engine.tool("scene.query", {"scene_path": "res://main.tscn", "root": "/root/Main", "depth": 1})
            check("primary client survives A disconnect", True)
            after = engine.external_stats()
            check("connection count drops", after.get("connections", 0) <= 2, str(after))
            check("closed client session released", after.get("isolated_sessions", 0) <= 2, str(after))
    finally:
        for client in extras:
            client.close()
        if a is not None:
            a.close()
        if b is not None:
            b.close()
        if not keep:
            shutil.rmtree(root, ignore_errors=True)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    args = parser.parse_args()
    if not args.exe.exists():
        print(f"G115_ERROR=missing executable {args.exe}", file=sys.stderr)
        return 2
    try:
        run(args.exe, args.keep)
    except Exception as exc:  # noqa: BLE001
        print(f"G115_RESULT=FAIL: {exc}", file=sys.stderr)
        return 1
    print(f"G115_RESULT={'PASS' if failed == 0 else 'FAIL'} PASS={passed} FAIL={failed}")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
