#!/usr/bin/env python3
"""最小 WebSocket + JSON-RPC 客户端（只用 Python 标准库）。

它不替你选工具，也不懂 Godot：只做四件事。
  1. 连上引擎的 `/agent` WebSocket，并校验握手；
  2. 发 `agent.hello`；
  3. 把命令行给的方法/工具请求原样发出去，打印回包；
  4. 把每次请求和回包追加到 `session.jsonl`，供 verify.py 核验。

用法（在包根目录）：
    python rpc.py hello --port 4311 --token dev
    python rpc.py list --port 4311 --detail names
    python rpc.py call scene.tree.get --args '{"depth":2,"limit":100}' --port 4311
    python rpc.py call scene.node.set --args '{"handle":3,"properties":{"position":[0,2.4,0]}}' --dry-run --port 4311
"""

from __future__ import annotations

import argparse
import base64
import hashlib
import json
import os
import socket
import struct
import sys
import time
from pathlib import Path

OP_CONT = 0x0
OP_TEXT = 0x1
OP_BINARY = 0x2
OP_CLOSE = 0x8
OP_PING = 0x9
OP_PONG = 0xA
WS_GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"


class WSError(Exception):
    pass


class ConnectionClosed(WSError):
    pass


class RpcError(Exception):
    def __init__(self, code, message, data=None):
        super().__init__(f"[{code}] {message}")
        self.code = code
        self.message = message
        self.data = data


def _mask(payload: bytes, key: bytes) -> bytes:
    if not payload:
        return b""
    n = len(payload)
    pad = (-n) % 4
    word = struct.unpack("!I", key)[0]
    total = n + pad
    words = struct.unpack(f"!{total // 4}I", payload + b"\x00" * pad)
    return b"".join(struct.pack("!I", w ^ word) for w in words)[:n]


def _frame(opcode: int, payload: bytes, masked: bool) -> bytes:
    head = bytearray([0x80 | (opcode & 0x0F)])
    n = len(payload)
    flag = 0x80 if masked else 0
    if n < 126:
        head.append(flag | n)
    elif n < (1 << 16):
        head.append(flag | 126)
        head += struct.pack("!H", n)
    else:
        head.append(flag | 127)
        head += struct.pack("!Q", n)
    if masked:
        key = os.urandom(4)
        return bytes(head) + key + _mask(payload, key)
    return bytes(head) + payload


class Client:
    def __init__(self, host: str = "127.0.0.1", port: int = 4311, timeout: float = 15.0):
        self.host = host
        self.port = port
        self.timeout = timeout
        self.sock: socket.socket | None = None
        self.next_id = 1

    def connect(self) -> None:
        self.sock = socket.create_connection((self.host, self.port), timeout=self.timeout)
        self.sock.settimeout(self.timeout)
        key = base64.b64encode(os.urandom(16)).decode("ascii")
        req = (
            "GET /agent HTTP/1.1\r\n"
            f"Host: {self.host}:{self.port}\r\n"
            "Upgrade: websocket\r\n"
            "Connection: Upgrade\r\n"
            f"Sec-WebSocket-Key: {key}\r\n"
            "Sec-WebSocket-Version: 13\r\n"
            "\r\n"
        )
        self.sock.sendall(req.encode("ascii"))
        buf = b""
        while b"\r\n\r\n" not in buf:
            chunk = self.sock.recv(4096)
            if not chunk:
                raise WSError("握手期间连接被关闭")
            buf += chunk
        head, _, _rest = buf.partition(b"\r\n\r\n")
        lines = head.decode("latin-1").split("\r\n")
        if " 101" not in lines[0]:
            raise WSError(f"握手被拒：{lines[0]}")
        fields = {}
        for line in lines[1:]:
            if ":" in line:
                k, v = line.split(":", 1)
                fields[k.strip().lower()] = v.strip()
        expect = base64.b64encode(hashlib.sha1((key + WS_GUID).encode("ascii")).digest()).decode("ascii")
        if fields.get("sec-websocket-accept") != expect:
            raise WSError("Sec-WebSocket-Accept 不匹配")

    def _recv_exact(self, n: int) -> bytes:
        assert self.sock is not None
        out = bytearray()
        while len(out) < n:
            chunk = self.sock.recv(n - len(out))
            if not chunk:
                raise ConnectionClosed("对端关闭连接")
            out += chunk
        return bytes(out)

    def recv_message(self) -> tuple[int, bytes]:
        frag = None
        acc = bytearray()
        while True:
            b1, b2 = self._recv_exact(2)
            fin = bool(b1 & 0x80)
            op = b1 & 0x0F
            masked = bool(b2 & 0x80)
            n = b2 & 0x7F
            if n == 126:
                n = struct.unpack("!H", self._recv_exact(2))[0]
            elif n == 127:
                n = struct.unpack("!Q", self._recv_exact(8))[0]
            key = self._recv_exact(4) if masked else None
            payload = self._recv_exact(n) if n else b""
            if key is not None:
                payload = _mask(payload, key)
            if op == OP_PING:
                assert self.sock is not None
                self.sock.sendall(_frame(OP_PONG, payload, True))
                continue
            if op == OP_PONG:
                continue
            if op == OP_CLOSE:
                raise ConnectionClosed("对端发了 close 帧")
            if op in (OP_TEXT, OP_BINARY):
                frag = op
                acc += payload
            elif op == OP_CONT:
                if frag is None:
                    raise WSError("收到没有前导帧的 continuation")
                acc += payload
            else:
                raise WSError(f"未知 opcode 0x{op:X}")
            if fin:
                return frag, bytes(acc)

    def send_json(self, obj) -> None:
        assert self.sock is not None
        self.sock.sendall(_frame(OP_TEXT, json.dumps(obj, ensure_ascii=False).encode("utf-8"), True))

    def call(self, method: str, params=None):
        rid = self.next_id
        self.next_id += 1
        frame = {"jsonrpc": "2.0", "id": rid, "method": method}
        if params is not None:
            frame["params"] = params
        self.send_json(frame)
        while True:
            op, payload = self.recv_message()
            if op != OP_TEXT:
                raise WSError("收到非文本帧；本客户端不处理二进制旁路")
            msg = json.loads(payload.decode("utf-8"))
            if isinstance(msg, list):
                continue
            if msg.get("id") is None:
                continue
            if msg.get("id") != rid:
                continue
            if msg.get("error") is not None:
                err = msg["error"]
                raise RpcError(err.get("code"), err.get("message", ""), err.get("data"))
            return msg["result"]

    def close(self) -> None:
        if self.sock is not None:
            try:
                self.sock.sendall(_frame(OP_CLOSE, struct.pack("!H", 1000), True))
            except OSError:
                pass
            try:
                self.sock.close()
            except OSError:
                pass
            self.sock = None


def append_log(path: str, request: dict, response) -> None:
    if not path:
        return
    entry = {"ts": time.time(), "request": request, "response": response}
    p = Path(path)
    if p.parent != Path("."):
        p.parent.mkdir(parents=True, exist_ok=True)
    with p.open("a", encoding="utf-8") as f:
        f.write(json.dumps(entry, ensure_ascii=False) + "\n")


def do_hello(client: Client, token: str, caps: list[str] | None, log: str) -> dict:
    params = {
        "protocol_version": 1,
        "client_name": "blind-test-kit",
        "client_version": "1.0.0",
    }
    if token:
        params["token"] = token
    if caps:
        params["requested_capabilities"] = caps
    request = {"jsonrpc": "2.0", "id": client.next_id, "method": "agent.hello", "params": params}
    try:
        result = client.call("agent.hello", params)
    except RpcError as e:
        append_log(log, request, {"error": {"code": e.code, "message": e.message, "data": e.data}})
        raise
    append_log(log, request, {"result": result})
    return result


def main(argv=None) -> int:
    common = argparse.ArgumentParser(add_help=False)
    common.add_argument("--host", default="127.0.0.1")
    common.add_argument("--port", type=int, default=4311)
    common.add_argument("--token", default="dev")
    common.add_argument("--log", default="session.jsonl")

    ap = argparse.ArgumentParser(description="GodotAgent 盲测最小 RPC 客户端", parents=[common])
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_hello = sub.add_parser("hello", parents=[common], help="只握手")
    p_hello.add_argument("--caps", default=None, help="逗号分隔；省略=拿启动档全集")

    p_list = sub.add_parser("list", parents=[common], help="列工具名")
    p_list.add_argument("--detail", default="names", choices=["names", "params", "schema"])

    p_call = sub.add_parser("call", parents=[common], help="调一个工具")
    p_call.add_argument("name")
    p_call.add_argument("--args", default="{}")
    p_call.add_argument("--dry-run", action="store_true")
    p_call.add_argument("--confirm", default=None)
    p_call.add_argument("--timeout-ms", type=int, default=30000)

    args = ap.parse_args(argv)
    caps = None
    if getattr(args, "caps", None):
        caps = [c.strip() for c in args.caps.split(",") if c.strip()]

    c = Client(args.host, args.port)
    try:
        c.connect()
        hello = do_hello(c, args.token, caps, args.log)
        print(f"[hello] tool_count={hello.get('tool_count')} mode={hello.get('mode')}", file=sys.stderr)
        if args.cmd == "hello":
            print(json.dumps(hello, ensure_ascii=False, indent=2))
            return 0
        if args.cmd == "list":
            result = c.call("tools.list", {"detail": args.detail})
            count = result.get("count")
            print(json.dumps(result, ensure_ascii=False, indent=2))
            print(f"[list] count={count}", file=sys.stderr)
            return 0

        try:
            tool_args = json.loads(args.args)
        except json.JSONDecodeError as e:
            print(f"--args 不是合法 JSON：{e}", file=sys.stderr)
            return 2
        params = {"name": args.name, "args": tool_args}
        if args.dry_run:
            params["dry_run"] = True
        if args.confirm:
            params["confirm"] = args.confirm
        if args.timeout_ms:
            params["timeout_ms"] = args.timeout_ms
        request = {"jsonrpc": "2.0", "id": 1, "method": "tools.call", "params": params}
        try:
            result = c.call("tools.call", params)
        except RpcError as e:
            append_log(args.log, request, {"error": {"code": e.code, "message": e.message, "data": e.data}})
            print(json.dumps({"code": e.code, "message": e.message, "data": e.data}, ensure_ascii=False, indent=2))
            return 1
        append_log(args.log, request, {"result": result})
        print(json.dumps(result, ensure_ascii=False, indent=2))
        return 0
    except RpcError as e:
        print(f"RPC 错误：{e}", file=sys.stderr)
        if e.data is not None:
            print(json.dumps(e.data, ensure_ascii=False, indent=2), file=sys.stderr)
        return 1
    except (OSError, WSError) as e:
        print(f"连接/协议错误：{type(e).__name__}: {e}", file=sys.stderr)
        return 3
    finally:
        c.close()


if __name__ == "__main__":
    sys.exit(main())
