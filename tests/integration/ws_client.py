"""ws_client.py — 最小 WebSocket 客户端 + JSON-RPC 2.0 封装（只用 Python 标准库）。

存在的意义：端到端测试不能依赖 `websockets` / `requests` / `pytest`。
一个测试工具如果自己需要装三个包才能跑，它就不会被跑。

范围（刻意只做这些）：
  - 客户端握手（RFC 6455 §4），并**校验** Sec-WebSocket-Accept —— 服务端算错就当场失败，
    而不是等到后面某条消息莫名其妙地超时。
  - 帧编解码：文本/二进制、分片（continuation）、ping/pong、close。
  - 阻塞读 + 超时；**不假设一次 recv 就是一帧**（这是手写 WS 客户端最常见的 bug）。
  - JSON-RPC 2.0：call / notify / batch，按 id 配对，错误抛异常而不是返回 None。
  - 保留**每一条响应的原始 JSON 文本**：数字类型回归（`id` 回 42 而不是 42.0）
    只能靠原始文本判断，`json.loads` 之后 42 和 42.0 长得像但类型不同。

刻意不做：压缩扩展、TLS、多路复用。测试走本机回环，这三样都不需要。

文件末尾的 `FakeServer` 是**协议替身**而不是"宽松的假实现"：它按冻结契约回包，
所以 `--self-test` 跑的是**和真引擎完全同一套断言**。它还有一个 `defects` 开关，
用来故意违约——那是给断言本身做负向对照（证明"断言真的会红"），
否则一条永远 PASS 的断言等于没有断言。
"""

from __future__ import annotations

import base64
import hashlib
import json
import os
import socket
import struct
import threading
import time

# ---------------------------------------------------------------------------
# 常量
# ---------------------------------------------------------------------------

OP_CONT = 0x0
OP_TEXT = 0x1
OP_BINARY = 0x2
OP_CLOSE = 0x8
OP_PING = 0x9
OP_PONG = 0xA

# RFC 6455 §1.3 规定的固定 GUID，握手校验用。
WS_GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"

MAX_HANDSHAKE_BYTES = 64 * 1024

# specs/protocol.toml 的协议版本（major.minor 协商，M1 只有 1.0）。
PROTOCOL_VERSION = 1


class WSError(Exception):
    """WebSocket 层错误（握手失败、帧非法、被对端关闭）。"""


class ConnectionClosed(WSError):
    """对端发了 close 帧，或连接被断开。"""

    def __init__(self, code: int, reason: str = ""):
        super().__init__(f"连接已关闭 code={code} reason={reason!r}")
        self.code = code
        self.reason = reason


class RpcError(Exception):
    """JSON-RPC 的 error 对象。

    刻意保留 hint 字段：我们自己的协议规范（specs/protocol.toml）要求业务错误
    必须带一句"怎么自我纠正"的 hint，测试里把它打出来，人才知道下一步该干什么。
    """

    def __init__(self, code: int, message: str, hint: str | None = None, data=None):
        super().__init__(f"[{code}] {message}")
        self.code = code
        self.message = message
        self.hint = hint
        self.data = data

    def __str__(self) -> str:
        text = f"[{self.code}] {self.message}"
        if self.hint:
            text += f"（hint: {self.hint}）"
        return text


# ---------------------------------------------------------------------------
# 帧编解码（客户端侧：发出必须掩码，接收必须容忍两种）
# ---------------------------------------------------------------------------


def _make_mask() -> bytes:
    return os.urandom(4)


def _apply_mask(payload: bytes, mask: bytes) -> bytes:
    """按 RFC 6455 §5.3 异或掩码。用 int 位运算按 4 字节步进，比逐字节快。"""
    if not payload:
        return b""
    n = len(payload)
    key = struct.unpack("!I", mask)[0]
    # 把 payload 补齐到 4 的倍数后整体异或，再截回原长度。
    pad = (-n) % 4
    buf = payload + b"\x00" * pad
    words = struct.unpack(f"!{len(buf) // 4}I", buf)
    out = b"".join(struct.pack("!I", w ^ key) for w in words)
    return out[:n]


def encode_frame(opcode: int, payload: bytes, *, mask: bool, fin: bool = True) -> bytes:
    """构造一个完整的（不炸开的）帧。测试流量都很小，不做 payload 分片。"""
    head = bytearray()
    head.append((0x80 if fin else 0x00) | (opcode & 0x0F))

    n = len(payload)
    mask_bit = 0x80 if mask else 0x00
    if n < 126:
        head.append(mask_bit | n)
    elif n < (1 << 16):
        head.append(mask_bit | 126)
        head += struct.pack("!H", n)
    else:
        head.append(mask_bit | 127)
        head += struct.pack("!Q", n)

    if mask:
        key = _make_mask()
        head += key
        return bytes(head) + _apply_mask(payload, key)
    return bytes(head) + payload


# ---------------------------------------------------------------------------
# 客户端
# ---------------------------------------------------------------------------


class WSClient:
    """阻塞式 WebSocket 客户端。一个实例对应一条连接。"""

    def __init__(self, host: str = "127.0.0.1", port: int = 4141, path: str = "/", timeout: float = 10.0):
        self.host = host
        self.port = port
        self.path = path if path.startswith("/") else "/" + path
        self.timeout = timeout
        self._sock: socket.socket | None = None
        self._closed = False

    # -- 连接 --------------------------------------------------------------

    def connect(self) -> None:
        """建立 TCP 连接并完成 WebSocket 握手。失败抛 WSError。"""
        deadline = time.monotonic() + self.timeout
        self._sock = socket.create_connection((self.host, self.port), timeout=self.timeout)
        self._sock.settimeout(self.timeout)
        self._closed = False

        key = base64.b64encode(_make_mask()).decode("ascii")
        request = (
            f"GET {self.path} HTTP/1.1\r\n"
            f"Host: {self.host}:{self.port}\r\n"
            "Upgrade: websocket\r\n"
            "Connection: Upgrade\r\n"
            f"Sec-WebSocket-Key: {key}\r\n"
            "Sec-WebSocket-Version: 13\r\n"
            "\r\n"
        )
        self._sock.sendall(request.encode("ascii"))

        header = self._read_http_header(deadline)
        lines = header.split("\r\n")
        status = lines[0]
        if " 101" not in status:
            raise WSError(f"握手被拒：{status!r}")

        fields = {}
        for line in lines[1:]:
            if ":" in line:
                k, v = line.split(":", 1)
                fields[k.strip().lower()] = v.strip()

        # 这不是形式主义：服务端若把 accept 算错，说明它对帧的理解也可疑。
        expect = base64.b64encode(hashlib.sha1((key + WS_GUID).encode("ascii")).digest()).decode("ascii")
        got = fields.get("sec-websocket-accept", "")
        if got != expect:
            raise WSError(f"Sec-WebSocket-Accept 不匹配：期望 {expect!r} 实际 {got!r}")

    def _read_http_header(self, deadline: float) -> str:
        assert self._sock is not None
        buf = b""
        while b"\r\n\r\n" not in buf:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise WSError("握手超时：没收到完整的 HTTP 响应头")
            self._sock.settimeout(remaining)
            chunk = self._sock.recv(4096)
            if not chunk:
                raise WSError("握手期间连接被对端关闭")
            buf += chunk
            if len(buf) > MAX_HANDSHAKE_BYTES:
                raise WSError("握手响应头过大")
        head, _, rest = buf.partition(b"\r\n\r\n")
        if rest:
            # 服务端可能把第一帧跟在 101 响应后面一起发过来。本测试不依赖这个行为，
            # 但发现了要报错——静默丢弃会导致"偶发丢消息"。
            raise WSError(f"握手响应后紧跟了 {len(rest)} 字节数据，本客户端不支持（请分开发送）")
        return head.decode("latin-1")

    # -- 基本读写 ----------------------------------------------------------

    def set_timeout(self, seconds: float) -> None:
        if self._sock is not None:
            self._sock.settimeout(seconds)

    def send_text(self, text: str) -> None:
        self._send_frame(OP_TEXT, text.encode("utf-8"))

    def send_binary(self, payload: bytes) -> None:
        self._send_frame(OP_BINARY, payload)

    def _send_frame(self, opcode: int, payload: bytes) -> None:
        if self._sock is None:
            raise WSError("还没连接")
        if self._closed:
            raise WSError("连接已关闭")
        self._sock.sendall(encode_frame(opcode, payload, mask=True))

    def _recv_exact(self, n: int) -> bytes:
        """读满 n 字节。**必须循环**：TCP 是字节流，一次 recv 给一半是常态。"""
        assert self._sock is not None
        buf = bytearray()
        while len(buf) < n:
            chunk = self._sock.recv(n - len(buf))
            if not chunk:
                raise ConnectionClosed(1006, "对端在帧中途关闭连接")
            buf += chunk
        return bytes(buf)

    def recv_message(self) -> tuple[int, bytes]:
        """读一条**完整的**消息（自动拼接分片、自动回 pong）。

        返回 (opcode, payload)，opcode 只会是 OP_TEXT 或 OP_BINARY。
        """
        assert self._sock is not None
        frag_op: int | None = None
        acc = bytearray()

        while True:
            b1, b2 = self._recv_exact(2)
            fin = bool(b1 & 0x80)
            opcode = b1 & 0x0F
            masked = bool(b2 & 0x80)
            length = b2 & 0x7F

            if length == 126:
                length = struct.unpack("!H", self._recv_exact(2))[0]
            elif length == 127:
                length = struct.unpack("!Q", self._recv_exact(8))[0]

            mask_key = self._recv_exact(4) if masked else None
            payload = self._recv_exact(length) if length else b""
            if mask_key is not None:
                payload = _apply_mask(payload, mask_key)

            if opcode == OP_PING:
                self._send_frame(OP_PONG, payload)
                continue
            if opcode == OP_PONG:
                continue
            if opcode == OP_CLOSE:
                code = struct.unpack("!H", payload[:2])[0] if len(payload) >= 2 else 1005
                reason = payload[2:].decode("utf-8", "replace")
                self._closed = True
                raise ConnectionClosed(code, reason)

            if opcode in (OP_TEXT, OP_BINARY):
                if frag_op is not None:
                    raise WSError("上一个分片消息还没结束，又收到了新的数据帧")
                frag_op = opcode
                acc += payload
            elif opcode == OP_CONT:
                if frag_op is None:
                    raise WSError("收到 continuation 帧，但前面没有数据帧")
                acc += payload
            else:
                raise WSError(f"未知 opcode 0x{opcode:X}")

            if fin:
                return frag_op, bytes(acc)

    def close(self, code: int = 1000, reason: str = "") -> None:
        if self._sock is None or self._closed:
            return
        try:
            body = struct.pack("!H", code) + reason.encode("utf-8")
            self._send_frame(OP_CLOSE, body)
        except OSError:
            pass
        finally:
            self._closed = True
            try:
                self._sock.close()
            except OSError:
                pass

    def __enter__(self) -> "WSClient":
        self.connect()
        return self

    def __exit__(self, *exc_info) -> None:
        self.close()


# ---------------------------------------------------------------------------
# JSON-RPC 封装
# ---------------------------------------------------------------------------


class JsonRpcClient:
    """在 WSClient 之上叠一层 JSON-RPC 2.0。

    设计取舍：请求是同步阻塞的（一次 call 期间不处理并发请求）。
    测试脚本是线性的，异步化只会带来"哪条响应配哪个调用"的不确定性。
    服务端推过来的通知（没有 id 的帧）不会被丢弃，而是存进 notifications 列表，
    测试可以断言"我应该收到 engine.ready"。
    """

    def __init__(self, ws: WSClient, default_timeout_ms: int = 30000):
        self.ws = ws
        self.default_timeout_ms = default_timeout_ms
        # 起始值故意不是 1：服务端若把 id 当成"第几条请求"来回，起始值 1 会让
        # 这个 bug 恰好被掩盖（第一条永远对得上）。
        self._next_id = 100
        self.notifications: list[dict] = []
        # id_key -> 原始 JSON 文本。数字类型回归（42 vs 42.0）只能看原文。
        self.raw_by_id: dict[tuple, str] = {}
        self.raw_messages: list[str] = []
        # 二进制旁路：stream_id -> {total, data, complete, error}
        self.binary_streams: dict[int, dict] = {}

    # -- 内部 --------------------------------------------------------------

    def _new_id(self) -> int:
        self._next_id += 1
        return self._next_id - 1

    @staticmethod
    def id_key(value) -> tuple:
        """把 id 归一成可比较的键。

        42 和 42.0 归到同一个键：类型错误应该由**断言**抓出来，
        而不该表现成"等不到响应"的 30 秒超时（那会把测试 bug 伪装成引擎挂死）。
        字符串 "42" 不归一——那是另一类错误，独立暴露。
        """
        if isinstance(value, bool):
            return ("bool", value)
        if isinstance(value, (int, float)):
            as_float = float(value)
            if as_float == int(as_float):
                return ("num", int(as_float))
            return ("num", as_float)
        return ("str", str(value))

    def _ingest_binary(self, payload: bytes) -> None:
        """解析 17 字节头并按 stream_id 聚合（docs/05 §8，大端）。"""
        if len(payload) < 17:
            raise WSError(f"二进制帧短于 17 字节头：{len(payload)}")
        kind, stream_id, total, offset = struct.unpack("!BQII", payload[:17])
        body = payload[17:]
        st = self.binary_streams.setdefault(
            stream_id, {"total": total, "data": bytearray(), "complete": False, "error": None}
        )
        if st["error"]:
            return
        if total != st["total"]:
            st["error"] = f"stream {stream_id} total_len 前后不一致：{st['total']} != {total}"
            return
        if offset != len(st["data"]):
            st["error"] = f"stream {stream_id} 乱序/缺口：offset={offset}，已有 {len(st['data'])}"
            return
        st["data"].extend(body)
        if len(st["data"]) > total:
            st["error"] = f"stream {stream_id} 超出 total_len"
            return
        if kind == 0x03:
            if len(st["data"]) != total:
                st["error"] = f"stream {stream_id} 结束时只有 {len(st['data'])}/{total} 字节"
            else:
                st["complete"] = True

    def read_binary(self, stream_id: int, timeout: float = 10.0) -> bytes:
        """读完一个二进制流并返回原始字节。

        调用前通常已经通过 `call(..., blob=True)` 拿到 `{__bin__, bytes}`；
        本方法会先看 `_read_until` 期间缓存的分片，不够再继续读 socket。
        """
        deadline = time.monotonic() + timeout
        while True:
            st = self.binary_streams.get(stream_id)
            if st and st["error"]:
                raise WSError(st["error"])
            if st and st["complete"]:
                return bytes(st["data"])
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                have = len(st["data"]) if st else 0
                total = st["total"] if st else 0
                raise TimeoutError(f"stream {stream_id} 超时：{have}/{total} 字节")
            self.ws.set_timeout(remaining)
            opcode, payload = self.ws.recv_message()
            if opcode == OP_BINARY:
                self._ingest_binary(payload)
                continue
            # 文本帧可能是事件或别的响应：不能丢，但这里只做最小归类。
            text = payload.decode("utf-8")
            self.raw_messages.append(text)
            msg = json.loads(text)
            for item in msg if isinstance(msg, list) else [msg]:
                if isinstance(item, dict) and item.get("id") is None:
                    self.notifications.append(item)
                elif isinstance(item, dict):
                    self.raw_by_id[self.id_key(item["id"])] = text


    def _read_until(self, want_ids: set, deadline: float) -> dict[tuple, dict]:
        """一直读到 want_ids 里的所有 id 都拿到响应为止。"""
        want = {self.id_key(i) for i in want_ids}
        got: dict[tuple, dict] = {}
        while not want.issubset(got.keys()):
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                missing = [i for i in want_ids if self.id_key(i) not in got]
                raise TimeoutError(f"等响应超时，还差这些 id: {sorted(missing)}；已收到 {len(got)} 条")
            self.ws.set_timeout(remaining)
            try:
                opcode, payload = self.ws.recv_message()
            except socket.timeout:
                missing = [i for i in want_ids if self.id_key(i) not in got]
                raise TimeoutError(f"等响应超时（socket 层），还差 id {sorted(missing)}")

            if opcode == OP_BINARY:
                self._ingest_binary(payload)
                continue
            text = payload.decode("utf-8")
            self.raw_messages.append(text)
            msg = json.loads(text)
            items = msg if isinstance(msg, list) else [msg]
            for item in items:
                if not isinstance(item, dict):
                    raise WSError(f"收到了不是对象的 JSON-RPC 消息：{item!r}")
                if item.get("id") is None:
                    self.notifications.append(item)
                    continue
                key = self.id_key(item["id"])
                got[key] = item
                self.raw_by_id[key] = text
        return got

    @staticmethod
    def _unwrap(item: dict):
        if "error" in item and item["error"] is not None:
            err = item["error"]
            raise RpcError(
                code=err.get("code"),
                message=err.get("message", ""),
                hint=err.get("hint") or (err.get("data") or {}).get("hint"),
                data=err.get("data"),
            )
        if "result" not in item:
            raise WSError(f"响应既没有 result 也没有 error：{item!r}")
        return item["result"]

    def _frame(self, method: str, params, rid):
        frame = {"jsonrpc": "2.0", "id": rid, "method": method}
        if params is not None:
            frame["params"] = params
        return frame

    # -- 公开 API ----------------------------------------------------------

    def call(self, method: str, params=None, timeout_ms: int | None = None, request_id=None):
        """发一个请求并等它的响应。

        `request_id` 允许指定 id —— 数字类型回归需要**确定的** id（42），
        自增 id 无法用来断言"回包 id 的类型没变"。
        """
        rid = request_id if request_id is not None else self._new_id()
        self.ws.send_text(json.dumps(self._frame(method, params, rid), ensure_ascii=False))

        budget_ms = timeout_ms if timeout_ms is not None else self.default_timeout_ms
        deadline = time.monotonic() + budget_ms / 1000.0
        got = self._read_until({rid}, deadline)
        return self._unwrap(got[self.id_key(rid)])

    def try_call(self, method: str, params=None, timeout_ms: int | None = None, request_id=None):
        """像 call，但把 RpcError 当返回值：返回 (ok, payload)。用于"期望失败"的断言。"""
        try:
            return True, self.call(method, params, timeout_ms, request_id=request_id)
        except RpcError as e:
            return False, e

    def notify(self, method: str, params=None) -> None:
        frame = {"jsonrpc": "2.0", "method": method}
        if params is not None:
            frame["params"] = params
        self.ws.send_text(json.dumps(frame, ensure_ascii=False))

    def batch(self, calls: list[tuple[str, object]], timeout_ms: int | None = None) -> list:
        """发一批请求，按**输入顺序**返回结果列表。"""
        ids = []
        frames = []
        for method, params in calls:
            rid = self._new_id()
            ids.append(rid)
            frames.append(self._frame(method, params, rid))
        self.ws.send_text(json.dumps(frames, ensure_ascii=False))

        budget_ms = timeout_ms if timeout_ms is not None else self.default_timeout_ms
        deadline = time.monotonic() + budget_ms / 1000.0
        got = self._read_until(set(ids), deadline)
        return [self._unwrap(got[self.id_key(rid)]) for rid in ids]

    def response_raw(self, request_id) -> str | None:
        """某条请求对应响应的**原始 JSON 文本**（数字类型断言用）。"""
        return self.raw_by_id.get(self.id_key(request_id))

    def expect_closed(self, timeout: float = 2.0) -> tuple[bool, str]:
        """断言对端在回完这条消息之后主动断开（pre_handshake_policy=reply_then_close）。

        返回 (是否已断开, 说明)。超时未断 → (False, "仍在连接")。
        """
        try:
            self.ws.set_timeout(timeout)
            while True:
                self.ws.recv_message()
        except ConnectionClosed as e:
            return True, str(e)
        except socket.timeout:
            return False, f"{timeout}s 内对端没有断开"
        except WSError as e:
            return True, f"连接异常断开：{e}"


# ---------------------------------------------------------------------------
# 假的 WebSocket 服务端（--self-test 用：协议替身 + 负向对照）
# ---------------------------------------------------------------------------

# 与 tests/fixtures/main.tscn 同构的一棵树，**故意复制一份**：
# 假服务端是"独立的协议替身"，不该去读仓库里的文件，否则它就不是独立的了。
# 复制带来的漂移风险由 test_m1.py 的 fixture 断言兜住（两边名字必须一致才会绿）。
#
# main.tscn: Main → Box, Cam, Group(→ ChildA(→ Deep), ChildB)
FAKE_TREE = [
    {"name": "Main", "path": "/root/Main", "type": "Node3D", "level": 0},
    {"name": "Box", "path": "/root/Main/Box", "type": "MeshInstance3D", "level": 1},
    {"name": "Cam", "path": "/root/Main/Cam", "type": "Camera3D", "level": 1},
    {"name": "Group", "path": "/root/Main/Group", "type": "Node3D", "level": 1},
    {"name": "ChildA", "path": "/root/Main/Group/ChildA", "type": "Node3D", "level": 2},
    {"name": "ChildB", "path": "/root/Main/Group/ChildB", "type": "Node3D", "level": 2},
    {"name": "Deep", "path": "/root/Main/Group/ChildA/Deep", "type": "Node3D", "level": 3},
]

# 假服务端认识的工具，字段照抄 specs/tools/*.toml。
FAKE_TOOLS = {
    "scene.tree.get": {
        "summary": "读取场景树结构",
        "capability": "scene.read",
        "tier": "T1",
        "undo": False,
        "dry_run": False,
        "async": False,
        "params": [
            {"name": "root", "type": "handle", "required": False,
             "description": "从哪个节点开始遍历"},
            {"name": "depth", "type": "int", "required": False, "default": 2, "min": 0, "max": 8,
             "description": "向下展开的层数"},
            {"name": "limit", "type": "int", "required": False, "default": 500, "min": 1, "max": 5000,
             "clamp": True, "description": "最多返回节点数，超过则 truncated=true"},
            {"name": "filter", "type": "object", "required": False,
             "description": "只返回匹配的节点"},
        ],
    },
    "scene.node.get": {
        "summary": "读取单个节点属性",
        "capability": "scene.read",
        "tier": "T1",
        "undo": False,
        "dry_run": False,
        "async": False,
        "params": [
            {"name": "handle", "type": "handle", "required": True, "description": "节点句柄"},
            {"name": "properties", "type": "array", "required": False,
             "description": "只取这些属性"},
            {"name": "include_defaults", "type": "bool", "required": False, "default": False,
             "description": "true = 连默认值一起返回"},
        ],
    },
    "scene.node.find": {
        "summary": "按名称/类型/路径查节点，返回句柄。agent 拿句柄的标准方式",
        "capability": "scene.read",
        "tier": "T1",
        "undo": False,
        "dry_run": False,
        "async": False,
        "params": [
            {"name": "path", "type": "string", "required": False,
             "description": "节点绝对路径，如 /root/Main/Player。给了就忽略其它条件"},
            {"name": "name", "type": "string", "required": False, "description": "节点名（精确匹配）"},
            {"name": "type", "type": "string", "required": False,
             "description": "类名或基类名（含继承匹配），如 Node3D"},
            {"name": "under", "type": "handle", "required": False, "description": "只在这个子树里找"},
            {"name": "limit", "type": "int", "required": False, "default": 20, "min": 1, "max": 1000,
             "description": "最多返回匹配数"},
        ],
    },
    "engine.classdb.describe": {
        "summary": "从 ClassDB 反射一个类",
        "capability": "engine.read",
        "tier": "T1",
        "undo": False,
        "dry_run": False,
        "async": False,
        "params": [
            {"name": "class", "type": "string", "required": True,
             "description": "类名，如 Node3D"},
            {"name": "detail", "type": "enum", "required": False, "default": "properties",
             "values": ["properties", "methods", "signals", "constants", "all"],
             "description": "只取哪一类成员"},
            {"name": "include_inherited", "type": "bool", "required": False, "default": True,
             "description": "true = 包含继承来的成员"},
        ],
    },
    # 零参数的只读界面工具：既证明 editor.ui.read 能力位能下发，
    # 也顺带覆盖"params 允许空数组"这条契约（有参数的工具覆盖不到它）。
    "editor_ui.state.snapshot": {
        "summary": "读界面状态快照：主屏幕、工具模式、可见面板、选中项",
        "capability": "editor.ui.read",
        "tier": "T1",
        "undo": False,
        "dry_run": False,
        "async": False,
        "params": [],
    },
}

# 假服务端认识的能力位。会话只申请其中一部分时，只看得见对应工具。
FAKE_CAPABILITIES = ("scene.read", "scene.write", "engine.read", "editor.undo", "resource.read",
                     "editor.ui.read", "fs.read", "render.read", "script.read")


class FakeServer:
    """一个只讲本协议最小子集的假服务端（但**按契约**讲）。

    用途有两个：
      1. `--self-test`：在引擎侧还没实现/没重编时，证明**测试自己是对的**。
         如果连假服务端都握不上手，那就不是引擎的问题。
      2. 负向对照：`defects` 打开时故意违约，用来证明断言真的会红。
    角色与客户端相反：服务端收到的帧带掩码，发出的帧不带掩码。
    """

    def __init__(self, handler=None, defects=(), fragment_replies: bool = False):
        self.defects = set(defects)
        self.handler = handler or self._contract_handler
        # 置 True 时把响应拆成两个帧发（text fin=0 + continuation fin=1），
        # 用来逼客户端走"分片拼接"那条代码路径 —— 那是手写客户端最容易漏的分支。
        self.fragment_replies = fragment_replies
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.sock.bind(("127.0.0.1", 0))
        self.sock.listen(8)
        self.port = self.sock.getsockname()[1]
        self._thread: threading.Thread | None = None
        self._conn_threads: list[threading.Thread] = []
        self._stop = threading.Event()
        self._conn_no = 0
        self.error: BaseException | None = None
        self.requests: list[dict] = []

    # -- 生命周期 ----------------------------------------------------------

    def start(self) -> "FakeServer":
        self._thread = threading.Thread(target=self._serve, daemon=True)
        self._thread.start()
        return self

    def stop(self, timeout: float = 5.0) -> None:
        self._stop.set()
        try:
            self.sock.close()
        except OSError:
            pass
        for t in [self._thread, *self._conn_threads]:
            if t is not None:
                t.join(timeout)

    def __enter__(self) -> "FakeServer":
        return self.start()

    def __exit__(self, *exc_info) -> None:
        self.stop()

    # -- 接入 --------------------------------------------------------------

    def _serve(self) -> None:
        self.sock.settimeout(0.2)
        try:
            while not self._stop.is_set():
                try:
                    conn, _ = self.sock.accept()
                except socket.timeout:
                    continue
                except OSError:
                    break
                self._conn_no += 1
                state = {
                    "conn": self._conn_no,
                    "hello": False,
                    "granted": [],
                    "close_after": False,
                }
                t = threading.Thread(target=self._serve_conn, args=(conn, state), daemon=True)
                t.start()
                self._conn_threads.append(t)
        except BaseException as e:  # noqa: BLE001 - 线程里的异常要带回主线程
            self.error = e

    def _serve_conn(self, conn: socket.socket, state: dict) -> None:
        try:
            conn.settimeout(15.0)
            self._handshake(conn)
            self._loop(conn, state)
        except (ConnectionClosed, OSError):
            pass  # 客户端正常断开，不是错误
        except BaseException as e:  # noqa: BLE001
            self.error = e
        finally:
            try:
                conn.close()
            except OSError:
                pass

    def _handshake(self, conn: socket.socket) -> None:
        buf = b""
        while b"\r\n\r\n" not in buf:
            chunk = conn.recv(4096)
            if not chunk:
                raise WSError("客户端在握手途中断开")
            buf += chunk
        head, _, _rest = buf.partition(b"\r\n\r\n")
        key = ""
        for line in head.decode("latin-1").split("\r\n"):
            if line.lower().startswith("sec-websocket-key:"):
                key = line.split(":", 1)[1].strip()
        if not key:
            raise WSError("客户端没发 Sec-WebSocket-Key")
        accept = base64.b64encode(hashlib.sha1((key + WS_GUID).encode("ascii")).digest()).decode("ascii")
        conn.sendall(
            (
                "HTTP/1.1 101 Switching Protocols\r\n"
                "Upgrade: websocket\r\n"
                "Connection: Upgrade\r\n"
                f"Sec-WebSocket-Accept: {accept}\r\n"
                "\r\n"
            ).encode("ascii")
        )

    def _loop(self, conn: socket.socket, state: dict) -> None:
        acc = bytearray()

        def recv_exact(n: int) -> bytes:
            while len(acc) < n:
                chunk = conn.recv(65536)
                if not chunk:
                    raise ConnectionClosed(1006, "客户端断开")
                acc.extend(chunk)
            out = bytes(acc[:n])
            del acc[:n]
            return out

        while True:
            b1, b2 = recv_exact(2)
            opcode = b1 & 0x0F
            masked = bool(b2 & 0x80)
            length = b2 & 0x7F
            if length == 126:
                length = struct.unpack("!H", recv_exact(2))[0]
            elif length == 127:
                length = struct.unpack("!Q", recv_exact(8))[0]
            mask_key = recv_exact(4) if masked else None
            payload = recv_exact(length) if length else b""
            if mask_key:
                payload = _apply_mask(payload, mask_key)

            if opcode == OP_CLOSE:
                try:
                    conn.sendall(encode_frame(OP_CLOSE, payload[:2], mask=False))
                except OSError:
                    pass
                return
            if opcode == OP_PING:
                conn.sendall(encode_frame(OP_PONG, payload, mask=False))
                continue
            if opcode != OP_TEXT:
                continue

            msg = json.loads(payload.decode("utf-8"))
            if isinstance(msg, list):
                # 批量：顶层是数组，逐条处理，把非空响应再打包成数组回过去
                self.requests.extend([m for m in msg if isinstance(m, dict)])
                replies = []
                for one in msg:
                    r = self.handler(one, state) if isinstance(one, dict) else None
                    if r is not None:
                        replies.append(r)
                if replies:
                    self._send_json(conn, self._apply_defects(replies))
            else:
                if isinstance(msg, dict):
                    self.requests.append(msg)
                reply = self.handler(msg, state) if isinstance(msg, dict) else None
                if reply is not None:
                    self._send_json(conn, self._apply_defects(reply))
            if state.get("close_after"):
                return

    # -- 发送 --------------------------------------------------------------

    def _apply_defects(self, obj):
        """负向对照：把 id 改成浮点，模拟"引擎把 42 序列化成 42.0"。"""
        if "id_float" in self.defects:
            for one in obj if isinstance(obj, list) else [obj]:
                if isinstance(one, dict) and isinstance(one.get("id"), int) and not isinstance(one.get("id"), bool):
                    one["id"] = float(one["id"])
        return obj

    def _send_json(self, conn: socket.socket, obj) -> None:
        data = json.dumps(obj, ensure_ascii=False).encode("utf-8")
        if self.fragment_replies and len(data) > 40:
            half = len(data) // 2
            conn.sendall(encode_frame(OP_TEXT, data[:half], mask=False, fin=False))
            conn.sendall(encode_frame(OP_CONT, data[half:], mask=False, fin=True))
        else:
            conn.sendall(encode_frame(OP_TEXT, data, mask=False))

    # -- 契约实现 ----------------------------------------------------------

    @staticmethod
    def _ok(rid, result):
        return {"jsonrpc": "2.0", "id": rid, "result": result}

    @staticmethod
    def _err(rid, code, message, hint=None, data=None):
        err = {"code": code, "message": message}
        if hint:
            err["hint"] = hint
        if data is not None:
            err["data"] = data
        return {"jsonrpc": "2.0", "id": rid, "error": err}

    @staticmethod
    def _visible(granted) -> list[str]:
        return [name for name, spec in FAKE_TOOLS.items() if spec["capability"] in granted]

    @staticmethod
    def _etag(granted) -> str:
        digest = hashlib.sha256("|".join(sorted(FakeServer._visible(granted))).encode()).hexdigest()
        return "sha256:" + digest[:16]

    def _tool_entry(self, name: str) -> dict:
        spec = FAKE_TOOLS[name]
        entry = {
            "name": name,
            "summary": spec["summary"],
            "capability": spec["capability"],
            "tier": spec["tier"],
            "params": [dict(p) for p in spec["params"]],
            "undo": spec["undo"],
            "dry_run": spec["dry_run"],
            "async": spec["async"],
        }
        if "no_tier" in self.defects:
            entry.pop("tier", None)
        return entry

    def _contract_handler(self, msg: dict, state: dict):
        method = msg.get("method")
        rid = msg.get("id")
        params = msg.get("params")
        if isinstance(params, dict):
            params = dict(params)
        elif params is None:
            params = {}
        else:
            params = {}

        if rid is None:
            return None  # 通知，不回包

        # specs/protocol.toml [connection]：unauthenticated_methods = ["agent.hello"]，
        # 违规 → -32003，且 reply_then_close。
        if not state["hello"] and method != "agent.hello":
            state["close_after"] = True
            return self._err(rid, -32003, "握手前只允许调用 agent.hello",
                             hint="先发 agent.hello", data={"method": method})

        if method == "agent.hello":
            return self._hello(rid, params, state)
        if method == "tools.list":
            return self._tools_list(rid, params, state)
        if method == "tools.call":
            return self._tools_call(rid, params, state)
        if method == "agent.bye":
            state["close_after"] = True
            return self._ok(rid, {"closed": True})
        return self._err(rid, -32601, f"方法不存在：{method}",
                         hint="调 tools.list 看可用工具")

    def _hello(self, rid, params, state):
        if "protocol_version" not in params:
            return self._err(rid, -32602, "缺少 protocol_version",
                             data={"param": "protocol_version"})
        if str(params.get("protocol_version")) != str(PROTOCOL_VERSION):
            return self._err(rid, -32010, f"协议版本不匹配：服务端 {PROTOCOL_VERSION}",
                             hint="客户端应使用 protocol_version=1")
        requested = params.get("requested_capabilities") or []
        if not isinstance(requested, list) or any(not isinstance(c, str) for c in requested):
            return self._err(rid, -32602, "requested_capabilities 必须是字符串数组",
                             data={"param": "requested_capabilities"})
        granted = [c for c in requested if c in FAKE_CAPABILITIES]
        state["hello"] = True
        state["granted"] = granted

        # engine 就是 Engine::get_version_info() 的**原样透传**（不是本仓库另造的形状）：
        # 版本串在 `string` 里，形如 "4.8-beta (custom_build)"。
        # 不要在引擎侧加 `version` 别名——那会制造第二个"版本号真相源"。
        engine = {
            "major": 4,
            "minor": 8,
            "patch": 0,
            "hex": 264192,
            "status": "beta",
            "build": "custom_build",
            "hash": "0000000000000000000000000000000000000000",
            "timestamp": 1794687290,
            "string": "4.8-beta (custom_build)",
        }
        if "engine_no_string" in self.defects:
            engine.pop("string", None)
        limits = {
            "max_batch_size": 64,
            "max_frame_bytes": 8 * 1024 * 1024,
            "max_request_timeout_ms": 30000,
            "max_tree_nodes_returned": 5000,
        }
        return self._ok(rid, {
            "session_id": f"s_fake{state['conn']:04d}",
            "engine": engine,
            "mode": "editor",
            "capabilities": granted,
            "tools_etag": self._etag(granted),
            "tool_count": len(self._visible(granted)),
            "limits": limits,
        })

    def _tools_list(self, rid, params, state):
        detail = params.get("detail")
        if detail is None:
            detail = "names" if "default_names" in self.defects else "params"
        if not isinstance(detail, str) or detail not in ("names", "params", "schema"):
            return self._err(rid, -32602, f"detail 取值不合法：{detail!r}",
                             data={"param": "detail"})
        etag = self._etag(state["granted"])
        client_etag = params.get("etag")
        if client_etag is not None and client_etag == etag:
            return self._ok(rid, {"unchanged": True, "etag": etag})

        names = self._visible(state["granted"])
        if detail == "names":
            return self._ok(rid, {"tools": sorted(names), "etag": etag, "count": len(names)})
        tools = [self._tool_entry(n) for n in names]
        return self._ok(rid, {"tools": tools, "etag": etag, "count": len(tools)})

    def _tools_call(self, rid, params, state):
        name = params.get("name")
        args = params.get("args") or {}
        if not isinstance(args, dict):
            return self._err(rid, -32602, "args 必须是对象", data={"param": "args"})
        if not isinstance(name, str):
            return self._err(rid, -32602, "缺少工具名 name", data={"param": "name"})

        visible = self._visible(state["granted"])
        if name not in FAKE_TOOLS or name not in visible:
            # tools.call 的 name 是**工具名**，不是 RPC 方法名：
            #   -32601 method_not_found 只给"JSON-RPC 方法不存在"（如 method="scene.foo"）
            #   -32005 tool_not_visible 给"工具名猜错 / 能力位不足"——故意不区分这两者，
            #          免得把工具清单泄露给没有能力的会话（specs/protocol.toml:104）。
            code = -32601 if "unknown_as_32601" in self.defects else -32005
            return self._err(rid, code, f"工具不存在或当前会话不可见：{name}",
                             hint="调 tools.list 看可用工具", data={"name": name})

        if name == "scene.tree.get":
            body = self._scene_tree_body(rid, args)
            if "error" in body:
                return body
            return self._ok(rid, self._envelope(body))
        if name == "scene.node.get":
            return self._ok(rid, self._envelope({"handle": args.get("handle"),
                                                 "properties": {}}))
        if name == "engine.classdb.describe":
            if not isinstance(args.get("class"), str):
                return self._err(rid, -32602, "class 必须是字符串", data={"param": "class"})
            return self._ok(rid, self._envelope({"class": args["class"],
                                                 "properties": [], "methods": []}))
        return self._ok(rid, self._envelope({}))

    @staticmethod
    def _envelope(body: dict) -> dict:
        """tools.call 的外壳：specs/protocol.toml 里 result = [ok, result, undo_seq, ms, dry_run]。"""
        return {"ok": True, "result": body, "undo_seq": 0, "ms": 0, "dry_run": False}

    def _scene_tree_body(self, rid, args):
        """返回工具输出本体（失败时返回 error 回包）。外壳由调用方套。"""
        depth = args.get("depth", 2)
        if isinstance(depth, bool) or not isinstance(depth, int):
            return self._err(rid, -32602, "depth 必须是整数", data={"param": "depth"})
        if depth < 0 or depth > 8:
            if "accept_depth_9" in self.defects:
                depth = max(0, min(8, depth))  # 故意违约：静默夹取
            else:
                return self._err(rid, -32602, f"depth 超出范围 [0,8]：{depth}",
                                 hint="depth 上限 8；越界不会夹取", data={"param": "depth"})

        limit = args.get("limit", 500)
        if isinstance(limit, bool) or not isinstance(limit, int):
            return self._err(rid, -32602, "limit 必须是整数", data={"param": "limit"})
        if limit < 1:
            return self._err(rid, -32602, f"limit 超出范围 [1,5000]：{limit}",
                             data={"param": "limit"})
        clamped = False
        if limit > 5000:
            limit = 5000  # 唯一例外：limit 超上限夹取而不报错
            clamped = True

        matched = [n for n in FAKE_TREE if n["level"] <= depth]
        nodes = matched[:limit]
        # 返回本体（不是整包）：外壳由 _tools_call 用 _envelope() 套。
        return {
            "nodes": [{"name": n["name"], "path": n["path"], "type": n["type"]} for n in nodes],
            # 引擎侧：truncated = 结果被截断 || args_clamped（夹取相对请求意图就是截断）
            "truncated": len(nodes) < len(matched) or clamped,
            "total_matched": len(matched),
            "root_path": "/root/Main",
        }