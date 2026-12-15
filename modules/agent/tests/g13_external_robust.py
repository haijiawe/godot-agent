"""G13 external bridge robustness checks.

Covers the boundary that G12 left open:
  - multiple clients are accepted and isolated (G115 supersedes the old
    single-client busy rejection);
  - a slow reader does not block the IO thread (non-blocking partial writes);
  - an oversized NDJSON line is rejected without corrupting the next request;
  - the bridge still answers after each rejection.

The test uses the real engine binary and raw sockets.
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


def write_json(stream, payload: dict) -> None:
    stream.write((json.dumps(payload, ensure_ascii=False) + "\n").encode("utf-8"))
    stream.flush()


def read_reply(stream) -> dict:
    line = stream.readline()
    if not line:
        raise RuntimeError("external bridge closed the connection")
    return json.loads(line.decode("utf-8"))


def close_raw(sock: socket.socket | None, stream) -> None:
    if stream is not None:
        try:
            stream.close()
        except OSError:
            pass
    if sock is not None:
        try:
            sock.close()
        except OSError:
            pass


def connect_raw(port: int, token: str, timeout: float = 15.0) -> tuple[socket.socket, object]:
    """Connect and initialize, retrying while the old client is still closing."""
    deadline = time.monotonic() + timeout
    last: Exception | None = None
    while time.monotonic() < deadline:
        sock = socket.create_connection(("127.0.0.1", port), timeout=5)
        sock.settimeout(30)
        stream = sock.makefile("rwb")
        try:
            write_json(stream, {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"token": token}})
            reply = read_reply(stream)
            if "error" not in reply:
                return sock, stream
            error = reply.get("error", {})
            if error.get("code") != -32000:
                raise RuntimeError(f"initialize failed: {reply}")
            close_raw(sock, stream)
            time.sleep(0.2)
        except Exception as exc:
            last = exc
            close_raw(sock, stream)
            time.sleep(0.2)
    raise RuntimeError(f"could not get a client slot: {last}")


root = Path(tempfile.mkdtemp(prefix="g13-external-test-"))
project = root / "project"
try:
    shutil.copytree(DEFAULT_FIXTURE, project)
    with V2Engine(exe=args.exe, project=project, token="g13") as engine:
        engine.tool("scene.open", {"path": "res://main.tscn"})
        engine.tool("scene.mutate", {"operations": [{
            "op": "create", "parent": "/root/Main", "type": "MeshInstance3D",
            "count": 100, "name_prefix": "G13Node_"}]})

        stats = engine.external_stats()
        required = {
            "listening",
            "requests",
            "responses",
            "parse_errors",
            "bytes_in",
            "bytes_out",
            "parse_us_total",
            "parse_us_max",
            "queue_wait_us_total",
            "queue_wait_us_max",
            "dispatch_us_total",
            "dispatch_us_max",
            "serialize_us_total",
            "serialize_us_max",
            "write_us_total",
            "write_us_max",
            "write_busy",
            "pending_output_bytes",
            "input_backpressure",
            "rejected_connections",
            "slow_client_disconnects",
        }
        missing = sorted(required - set(stats))
        check("stats has G13 fields", not missing, str(missing))
        check("stats starts listening", stats.get("listening") is True)
        check("stats initial parse clean", stats.get("parse_errors") == 0, str(stats))

        # A second client is accepted independently; both remain usable.
        sock2 = socket.create_connection(("127.0.0.1", engine.port), timeout=5)
        sock2.settimeout(10)
        stream2 = sock2.makefile("rwb")
        try:
            write_json(stream2, {"jsonrpc": "2.0", "id": 7, "method": "initialize", "params": {"token": "g13"}})
            second = read_reply(stream2)
            check("second client accepted", "result" in second and "error" not in second, str(second))
            write_json(stream2, {"jsonrpc": "2.0", "id": 8, "method": "tools/list"})
            second_list = read_reply(stream2)
            tools = second_list.get("result", {}).get("tools", [])
            check("second client lists tools", isinstance(tools, list) and len(tools) > 0, str(second_list)[:200])
        finally:
            close_raw(sock2, stream2)

        engine.tool("scene.query", {"root": "/root/Main", "depth": 1})
        check("first client survives second client", True)
        stats = engine.external_stats()
        check("multi-client peak counted", stats.get("peak_connections", 0) >= 2, str(stats))

        # Release the normal client; the bridge accepts one raw client afterwards.
        engine.stream.close()
        engine.stream = None
        engine.sock.close()
        engine.sock = None
        time.sleep(0.5)
        sock, stream = connect_raw(engine.port, "g13")
        try:
            # Do not read while the server produces a large response backlog.
            # A blocking put_data would stall the IO loop; non-blocking partial
            # writes must return ERR_BUSY and be retried.
            count = 240
            for index in range(count):
                write_json(stream, {"jsonrpc": "2.0", "id": 100 + index, "method": "tools/list"})
            write_json(stream, {"jsonrpc": "2.0", "id": 9999, "method": "external/stats"})
            time.sleep(2.0)
            for _ in range(count + 1):
                reply = read_reply(stream)
            slow_stats = reply.get("result", {})
            check("slow reader gets stats", bool(slow_stats), str(reply)[:200])
            check("slow reader drained backlog", slow_stats.get("bytes_out", 0) > 100000, str(slow_stats))
            check("slow reader not disconnected", slow_stats.get("slow_client_disconnects", 0) == 0, str(slow_stats))
            check("slow reader response bytes", slow_stats.get("bytes_out", 0) > 0, str(slow_stats))
        finally:
            close_raw(sock, stream)

        # A client that stops reading must not be cut off, but its unsent output
        # must stay bounded: the bridge holds further responses back until it
        # reads instead of buffering many MB and dropping the connection.
        # A 100-node scene.query is ~20 KiB; 500 pipelined responses are ~10 MiB,
        # well past the 8 MiB pending-output cap.
        time.sleep(0.4)
        sock, stream = connect_raw(engine.port, "g13")
        try:
            for index in range(500):
                write_json(stream, {"jsonrpc": "2.0", "id": 30000 + index, "method": "tools/call", "params": {
                    "name": "scene.query",
                    "arguments": {"root": "/root/Main", "depth": 2},
                }})
            time.sleep(2.0)
            # While that client is stalled another connection must still be
            # answered promptly and must see a bounded backlog.
            peer, peer_stream = connect_raw(engine.port, "g13")
            try:
                write_json(peer_stream, {"jsonrpc": "2.0", "id": 30998, "method": "external/stats"})
                stalled_stats = read_reply(peer_stream).get("result", {})
            finally:
                close_raw(peer, peer_stream)
            check("stalled client keeps its connection",
                  stalled_stats.get("slow_client_disconnects", 0) == 0, str(stalled_stats))
            check("stalled client output stays bounded",
                  stalled_stats.get("pending_output_bytes", 0) <= 8 * 1024 * 1024, str(stalled_stats))
            # Reading now releases the backlog: every request must still be
            # answered, in order, with nothing silently dropped.
            replies = [read_reply(stream).get("id") for _ in range(500)]
            check("stalled client receives every reply",
                  replies == [30000 + index for index in range(500)],
                  "%d replies, first=%r last=%r" % (len(replies), replies[0], replies[-1]))
        finally:
            close_raw(sock, stream)

        # Oversized request is rejected; the same connection can still ping.
        time.sleep(0.4)
        sock, stream = connect_raw(engine.port, "g13")
        try:
            oversized = {
                "jsonrpc": "2.0",
                "id": 20000,
                "method": "ping",
                "params": {"pad": "x" * (4 * 1024 * 1024 + 1024)},
            }
            sock.sendall((json.dumps(oversized, ensure_ascii=False) + "\n").encode("utf-8"))
            saw_oversize = False
            for _ in range(10):
                reply = read_reply(stream)
                error = reply.get("error", {})
                if error.get("code") == -32700 and "4 MiB" in str(error.get("message", "")):
                    saw_oversize = True
                    break
            check("oversized request rejected", saw_oversize)

            write_json(stream, {"jsonrpc": "2.0", "id": 20001, "method": "ping"})
            ping_ok = False
            for _ in range(20):
                reply = read_reply(stream)
                if reply.get("id") == 20001:
                    ping_ok = "result" in reply
                    break
            check("bridge answers after oversized request", ping_ok)
        finally:
            close_raw(sock, stream)
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"G13_EXTERNAL_ROBUST={'PASS' if failed == 0 else 'FAIL'} PASS={passed} FAIL={failed}")
sys.exit(1 if failed else 0)
