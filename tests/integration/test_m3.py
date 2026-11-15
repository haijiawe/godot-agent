#!/usr/bin/env python3
"""test_m3.py — M3 契约验收：写操作 + 撤销（一套断言，两种跑法）。

两种跑法：
  python tests/integration/test_m3.py --self-test   假服务端，不依赖引擎（无引擎环境的回归网）
  python tests/integration/test_m3.py --port 4141   连真引擎（必须用 --agent-write 起，见 run_engine.py）

为什么同一套断言跑两遍：真引擎模式下断言证明"引擎对"；--self-test 模式下**同一个函数**
证明"断言本身对"。另加负向对照（故意违约的假服务端），证明这些断言真的会红——
一条永远 PASS 的断言等于没有断言。

断言依据是**冻结契约**，不是当前实现：
  A. specs/capabilities.toml [profiles] —— 只读 6 个能力位 / editor 档 12 个；
     写工具只在拿到 scene.write 等能力位时可见（specs/protocol.toml tool_not_visible）。
  B. specs/tools/scene.toml —— 12 个 scene/editor 工具的参数/返回/错误码/tier/undo/dry_run。
  C. docs/06-tool-surface.md §3.3.1 —— path 必须是**逻辑路径**（/root/Main/Box），
     绝不是 /root/@EditorNode@20502/.../@SubViewport@9892/...。§3.3.2 属性值编码表。
     §3.3.3 dry_run 计划的形状（steps 是数组、step_count 是长度、target 是逻辑路径）。
  D. specs/protocol.toml —— tools.call 的结果信封是 {ok, result, undo_seq, ms, dry_run}；
     undo_seq 为 null 表示"没有可撤销步骤"，**不是 0**。
  E. specs/protocol.toml [params] —— 越界一律 reject（回 invalid_params），
     只有 limit 例外（夹取 + truncated=true）。
  F. specs/tools/scene.toml `scene.node.create` 的 [[tool.returns]] notes ——
     `task_id` 在 M4 任务队列落地前**不返回**（返回恒为 null 的字段会让 agent 以为可以轮询）。

错误码（engine/modules/agenthost/protocol/errors.gen.h，来自 specs/protocol.toml）：
  -32602 invalid_params   -32005 tool_not_visible   -32006 stale_handle
  -32007 not_found        -32011 precondition_failed -32012 confirmation_required
  -32014 conflict
"""

from __future__ import annotations

import argparse
import json
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from ws_client import (  # noqa: E402 - 先插 sys.path 再导入
    FakeServer,
    JsonRpcClient,
    RpcError,
    WSError,
    WSClient,
    PROTOCOL_VERSION,
)

# ---------------------------------------------------------------------------
# 契约常量（改这些就是在改契约，先改 specs/）
# ---------------------------------------------------------------------------

# specs/capabilities.toml [profiles.read-only] / [profiles.editor]
READ_ONLY_CAPS = [
    "engine.read",
    "fs.read",
    "render.read",
    "resource.read",
    "scene.read",
    "script.read",
]
EDITOR_WRITE_CAPS = [
    "editor.scene",
    "editor.select",
    "editor.undo",
    "engine.read",
    "fs.read",
    "render.read",
    "resource.read",
    "resource.write",
    "scene.read",
    "scene.write",
    "script.read",
    "undo.inspect",
]

# 写档比只读档多出来的 10 个工具（真机实测差集，2026-11-16）。
# 这不是"猜测"，是 hello.tool_count 20 vs 10 的差集；逐个断言可见性。
WRITE_ONLY_TOOLS = [
    "editor.scene.open",
    "editor.selection.get",
    "editor.undo",
    "fs.write",
    "resource.reimport",
    "scene.node.create",
    "scene.node.delete",
    "scene.node.reparent",
    "scene.node.set",
    "scene.signal.connect",
]

# 只读档也能看见的 10 个工具（M1 的 4 个 + 资源/渲染/引擎信息 6 个）。
READ_ONLY_TOOLS = [
    "engine.classdb.describe",
    "engine.info",
    "engine.stats",
    "fs.read",
    "render.screenshot",
    "resource.info",
    "resource.list",
    "scene.node.find",
    "scene.node.get",
    "scene.tree.get",
]

ALL_WRITE_MODE_TOOLS = sorted(set(WRITE_ONLY_TOOLS) | set(READ_ONLY_TOOLS))

# 5 个"真写"工具：undo=true + dry_run=true（specs/tools/scene.toml）。
UNDOABLE_WRITE_TOOLS = [
    "scene.node.create",
    "scene.node.delete",
    "scene.node.set",
    "scene.node.reparent",
    "scene.signal.connect",
]

# 非 undo 的写档工具（打开场景 / 撤销本身 / 读选中）：它们不该出现在撤销栈里。
NON_UNDO_WRITE_TOOLS = ["editor.scene.open", "editor.selection.get", "editor.undo"]

TIER_VALUES = {"T1", "T2", "T3"}

# 撤销动作名前缀是**契约**（specs/tools/scene.toml editor.undo 的 agent_only 判定依据，
# 定义在 engine/modules/agenthost/undo/undo_seam.h）。写成 "agent:" 会让 agent 撤不动自己做的事。
AGENT_ACTION_PREFIX = "[agent] "

# 测试自己创建的节点都用这个前缀，收尾时据此判断有没有残留。
TEST_PREFIX = "T3Probe"

# tests/fixtures/main.tscn 的初始节点集合（假服务端照着建一份，真引擎上作为基线）
FIXTURE_NAMES = {"Main", "Box", "Cam", "Group", "ChildA", "ChildB", "Deep"}

# 逻辑路径里绝不允许出现的编辑器内部标记（docs/06 §3.3.1）。
# 这些 token 里含实例号，每次启动都不同 —— 出现一次就说明路径没按契约重建。
FORBIDDEN_PATH_TOKENS = ["@EditorNode@", "@SubViewport@", "@Panel@", "@"]

# 错误码（engine/modules/agenthost/protocol/errors.gen.h）
E_INVALID_PARAMS = -32602
E_TOOL_NOT_VISIBLE = -32005
E_STALE_HANDLE = -32006
E_NOT_FOUND = -32007
E_PRECONDITION = -32011
E_CONFIRM = -32012
E_CONFLICT = -32014


def _hello_params(caps):
    return {
        "protocol_version": PROTOCOL_VERSION,
        "client_name": "dsh-m3-tests",
        "client_version": "0.1.0",
        "requested_capabilities": list(caps),
        "token": "dev",
    }


# ---------------------------------------------------------------------------
# 断言器
# ---------------------------------------------------------------------------


class Checker:
    """记 PASS/FAIL/WARN，失败时打印"期望 / 实际 / 对应契约第几节"。

    契约引用（ref）是硬要求：断言红的时候，人不用回去读测试代码才知道违反了哪一条。
    """

    def __init__(self, title: str, quiet: bool = False):
        self.title = title
        self.quiet = quiet
        self.passed = 0
        self.warned = 0
        self.failures: list[str] = []

    def ok(self, cond, name: str, expected=None, actual=None, ref: str = "") -> bool:
        if cond:
            self.passed += 1
            if not self.quiet:
                print(f"  PASS  {name}")
            return True
        self.failures.append(name)
        if not self.quiet:
            print(f"  FAIL  {name}")
            print(f"        期望 {_brief(expected)}")
            print(f"        实际 {_brief(actual)}")
            if ref:
                print(f"        契约 {ref}")
        return False

    def eq(self, actual, expected, name: str, ref: str = "") -> bool:
        return self.ok(actual == expected, name, expected, actual, ref)

    def warn(self, name: str, detail: str = "", ref: str = "") -> None:
        self.warned += 1
        if not self.quiet:
            tail = f"：{detail}" if detail else ""
            ref_txt = f"（契约 {ref}）" if ref else ""
            print(f"  WARN  {name}{tail}{ref_txt}")

    def summary(self) -> int:
        print()
        print("-" * 72)
        print(f"{self.title}：通过 {self.passed}  失败 {len(self.failures)}  警告 {self.warned}")
        for name in self.failures:
            print(f"  未通过：{name}")
        print("结论：" + ("PASS" if not self.failures else "FAIL"))
        return 0 if not self.failures else 1


def _brief(value, limit: int = 300) -> str:
    """把值压成一行，避免 FAIL 时刷屏。"""
    try:
        text = json.dumps(value, ensure_ascii=False, default=str)
    except (TypeError, ValueError):
        text = repr(value)
    return text if len(text) <= limit else text[:limit] + "…"


def _describe(ok: bool, payload) -> str:
    if ok:
        return f"成功 {_brief(payload)}"
    if isinstance(payload, RpcError):
        tail = f"（hint: {payload.hint}）" if payload.hint else ""
        return f"[{payload.code}] {payload.message}{tail} {_brief(payload.data)}"
    return repr(payload)


def _bad_paths(paths) -> list:
    """过滤出违反 §3.3.1 的路径：不是 /root/ 开头，或含编辑器实例号标记。"""
    bad = []
    for p in paths:
        if not isinstance(p, str):
            bad.append(p)
            continue
        if not p.startswith("/root/"):
            bad.append(p)
            continue
        for token in FORBIDDEN_PATH_TOKENS:
            if token in p:
                bad.append(p)
                break
    return bad


def _walk(nodes) -> list[dict]:
    """scene.tree.get 的 nodes 是平铺数组（前端已按树展开），逐条当字典用。"""
    return [n for n in (nodes or []) if isinstance(n, dict)]


def _names(nodes) -> list[str]:
    return [n.get("name") for n in _walk(nodes)]


def _paths(nodes) -> list[str]:
    return [n.get("path") for n in _walk(nodes)]


def _find_by_name(nodes, name):
    for n in _walk(nodes):
        if n.get("name") == name:
            return n
    return None


# ---------------------------------------------------------------------------
# 调用工具的小包装
# ---------------------------------------------------------------------------


def call_tool(rpc: JsonRpcClient, name: str, args=None, dry_run=None, timeout_ms=None):
    """调一个工具，返回 (ok, payload)。payload 成功时是结果信封，失败时是 RpcError。"""
    params = {"name": name, "args": args if args is not None else {}}
    if dry_run is not None:
        params["dry_run"] = dry_run
    return rpc.try_call("tools.call", params, timeout_ms=timeout_ms)


def tree_get(rpc: JsonRpcClient, depth: int = 8, root=None):
    ok, res = call_tool(rpc, "scene.tree.get", {"depth": depth})
    if not ok:
        return ok, res
    body = (res or {}).get("result") or {}
    return True, body


def find_node(rpc: JsonRpcClient, path: str):
    ok, res = call_tool(rpc, "scene.node.find", {"path": path})
    if not ok:
        return ok, res
    body = (res or {}).get("result") or {}
    matches = body.get("matches") or []
    return True, (matches[0] if matches else None)


def node_get(rpc: JsonRpcClient, handle):
    ok, res = call_tool(rpc, "scene.node.get", {"handle": handle})
    if not ok:
        return ok, res
    return True, (res or {}).get("result") or {}


# ===========================================================================
# 假服务端：按契约讲 M3 的协议子集（--self-test 与负向对照用）
# ===========================================================================

# 初始场景，与 tests/fixtures/main.tscn 同构。**故意复制一份**：
# 假服务端是独立的协议替身，不该去读仓库里的文件；两边漂移由 fixture 断言兜住。
FAKE_INITIAL = [
    # (handle, name, type, parent_handle, index)
    (1, "Main", "Node3D", None, 0),
    (2, "Box", "MeshInstance3D", 1, 0),
    (3, "Cam", "Camera3D", 1, 1),
    (4, "Group", "Node3D", 1, 2),
    (5, "ChildA", "Node3D", 4, 0),
    (6, "ChildB", "Node3D", 4, 1),
    (7, "Deep", "Node3D", 5, 0),
]

# 属性 → 期望的引擎类型（docs/06 §3.3.2 表的一个子集，够测就行）。
FAKE_PROP_TYPES = {
    "position": "Vector3",
    "rotation": "Vector3",
    "scale": "Vector3",
    "visible": "bool",
    "speed": "float",
}


class FakeToolError(Exception):
    """假服务端内部用：抛出来变成一条 JSON-RPC 错误响应。"""

    def __init__(self, code: int, message: str, hint=None, data=None):
        super().__init__(message)
        self.code = code
        self.message = message
        self.hint = hint
        self.data = data or {}


class M3Handler:
    """按冻结契约实现的假服务端（覆盖 M1 的只读子集 + M3 的写子集）。

    为什么要有它：engine 侧的写工具可能还没编进二进制、或者正被别的单元改。
    假服务端让断言可以先自成一体地跑起来（`--self-test` 秒级返回），
    并给断言本身做负向对照（`defects`）。
    """

    def __init__(self, defects=()):
        self.defects = set(defects)

    # -- 场景模型 ----------------------------------------------------------

    @staticmethod
    def _scene(state):
        if "nodes" not in state:
            state["nodes"] = {
                h: {"name": n, "type": t, "parent": p, "index": i,
                    "props": {"position": {"x": 0.0, "y": 0.0, "z": 0.0}}}
                for (h, n, t, p, i) in FAKE_INITIAL
            }
            state["root"] = 1
            state["next_handle"] = 1000
            state["undo"] = []
            state["connections"] = set()
        return state["nodes"]

    def _logical(self, state, handle) -> str:
        """逻辑路径（内部用，永不变成真实路径）：/root/Main/Group/ChildA。"""
        nodes = self._scene(state)
        chain = []
        h = handle
        while h is not None and h in nodes:
            chain.append(nodes[h]["name"])
            h = nodes[h]["parent"]
        chain.reverse()
        return "/root/" + "/".join(chain)

    def _path(self, state, handle) -> str:
        """对外路径。defect[path_real] 打开时故意回真实路径（含 @EditorNode@ 实例号）。

        这正是修复前实现的输出：编辑器把当前编辑场景挂在 SubViewport 底下，
        `node->get_path()` 拿到的就是这种带实例号的路径（docs/06 §3.3.1 的反例）。
        """
        logical = self._logical(state, handle)  # "/root/Main/Box"
        if "path_real" in self.defects:
            tail = logical[len("/root/"):]  # "Main/Box"
            return "/root/@EditorNode@20502/@Panel@14/@SubViewport@9892/" + tail
        return logical

    def _children(self, state, handle) -> list[int]:
        nodes = self._scene(state)
        kids = [(nodes[h]["index"], h) for h in nodes if nodes[h]["parent"] == handle]
        return [h for (_, h) in sorted(kids)]

    def _subtree(self, state, handle) -> list[int]:
        out = [handle]
        for child in self._children(state, handle):
            out.extend(self._subtree(state, child))
        return out

    def _new_handle(self, state) -> int:
        state["next_handle"] += 1
        return state["next_handle"]

    # -- 属性值编码（docs/06 §3.3.2）--------------------------------------

    def _coerce_props(self, props) -> dict:
        if props is None:
            return {}
        if not isinstance(props, dict):
            raise FakeToolError(E_INVALID_PARAMS, "properties 必须是对象",
                                data={"param": "properties", "got": type(props).__name__})
        out = {}
        for key, value in props.items():
            expected = FAKE_PROP_TYPES.get(key)
            if expected is None:
                raise FakeToolError(
                    E_INVALID_PARAMS, f"属性 {key} 不在 §3.3.2 转换表内",
                    hint="表外类型刻意不做隐式转换",
                    data={"property": key, "expected": "table-listed type",
                          "got": type(value).__name__})
            out[key] = self._coerce_value(key, value, expected)
        return out

    @staticmethod
    def _coerce_value(prop, value, expected):
        if expected == "Vector3":
            if isinstance(value, (list, tuple)) and len(value) == 3 and \
                    all(isinstance(v, (int, float)) and not isinstance(v, bool) for v in value):
                return {"x": float(value[0]), "y": float(value[1]), "z": float(value[2])}
            if isinstance(value, dict) and set(value.keys()) == {"x", "y", "z"} and \
                    all(isinstance(v, (int, float)) and not isinstance(v, bool) for v in value.values()):
                return {"x": float(value["x"]), "y": float(value["y"]), "z": float(value["z"])}
            raise FakeToolError(
                E_INVALID_PARAMS, f"{prop} 期望 Vector3（[x,y,z] 或 {{x,y,z}}）",
                hint="见 docs/06-tool-surface.md §3.3.2",
                data={"property": prop, "expected": "Vector3", "got": _brief(value, 80)})
        if expected == "bool":
            if not isinstance(value, bool):
                raise FakeToolError(E_INVALID_PARAMS, f"{prop} 期望 bool",
                                    data={"property": prop, "expected": "bool",
                                          "got": type(value).__name__})
            return value
        if expected == "float":
            if isinstance(value, bool) or not isinstance(value, (int, float)):
                raise FakeToolError(E_INVALID_PARAMS, f"{prop} 期望数字",
                                    data={"property": prop, "expected": "float",
                                          "got": type(value).__name__})
            return float(value)
        return value

    # -- 生效 --------------------------------------------------------------

    @staticmethod
    def _raw(rid, result):
        """元信息方法（agent.hello / tools.list / agent.bye）的响应：result 就是载荷本身。

        只有 tools.call 才套 {ok, result, undo_seq, ms, dry_run} 信封
        （specs/protocol.toml 的 tools.call result 定义）。
        """
        return {"jsonrpc": "2.0", "id": rid, "result": result}

    @staticmethod
    def _ok(rid, result, undo_seq=None, dry_run=False):
        return {"jsonrpc": "2.0", "id": rid,
                "result": {"ok": True, "result": result, "undo_seq": undo_seq,
                           "ms": 0, "dry_run": dry_run}}

    @staticmethod
    def _err(rid, err: FakeToolError):
        body = {"code": err.code, "message": err.message}
        if err.hint:
            body["hint"] = err.hint
        if err.data:
            body["data"] = err.data
        return {"jsonrpc": "2.0", "id": rid, "error": body}

    def __call__(self, msg, state):
        return self._handle(msg, state)

    def _handle(self, msg, state):
        method = msg.get("method")
        rid = msg.get("id")
        params = msg.get("params")
        params = dict(params) if isinstance(params, dict) else {}

        if rid is None:
            return None  # 通知不回包

        try:
            if not state.get("hello") and method != "agent.hello":
                state["close_after"] = True
                raise FakeToolError(-32003, "握手前只允许调用 agent.hello",
                                    hint="先发 agent.hello", data={"method": method})
            if method == "agent.hello":
                return self._hello(rid, params, state)
            if method == "tools.list":
                return self._tools_list(rid, params, state)
            if method == "tools.call":
                return self._tools_call(rid, params, state)
            if method in ("agent.bye", "$/cancel", "$/progress"):
                if method == "agent.bye":
                    state["close_after"] = True
                return self._raw(rid, {"closed": True})
            raise FakeToolError(-32601, f"方法不存在：{method}",
                                hint="调 tools.list 看可用工具")
        except FakeToolError as e:
            return self._err(rid, e)

    # -- 元信息 ------------------------------------------------------------

    def _visible(self, state) -> list[str]:
        granted = state.get("granted") or []
        return [n for n in ALL_WRITE_MODE_TOOLS if TOOL_CAPABILITY[n] in granted]

    def _hello(self, rid, params, state):
        if "protocol_version" not in params:
            raise FakeToolError(E_INVALID_PARAMS, "缺少 protocol_version",
                                data={"param": "protocol_version"})
        if str(params.get("protocol_version")) != str(PROTOCOL_VERSION):
            raise FakeToolError(-32010, "协议版本不匹配",
                                hint="客户端应使用 protocol_version=1")
        requested = params.get("requested_capabilities") or []
        granted = [c for c in requested if c in EDITOR_WRITE_CAPS]
        state["hello"] = True
        state["granted"] = granted
        self._scene(state)
        engine = {
            "major": 4, "minor": 8, "patch": 0, "hex": 264192,
            "status": "beta", "build": "custom_build",
            "hash": "0" * 40, "timestamp": 1794687290,
            "string": "4.8-beta (custom_build)",
        }
        return self._raw(rid, {
            "session_id": f"s_fake{state['conn']:04d}",
            "engine": engine,
            "mode": "editor",
            "capabilities": granted,
            "tools_etag": "t1-fake",
            "tool_count": len(self._visible(state)),
            "limits": {"max_batch_size": 64, "max_frame_bytes": 8 * 1024 * 1024,
                       "max_request_timeout_ms": 30000, "max_tree_nodes_returned": 5000},
        })

    def _tool_entry(self, name):
        cap = TOOL_CAPABILITY[name]
        tier = TOOL_TIER[name]
        # TOOL_UNDO/TOOL_DRY_RUN 只登记 true 的少数工具；缺省即 false
        undo = TOOL_UNDO.get(name, False)
        dry = TOOL_DRY_RUN.get(name, False)
        return {
            "name": name, "summary": f"{name} 的摘要", "capability": cap, "tier": tier,
            "params": [dict(p) for p in TOOL_PARAMS.get(name, [])],
            "undo": undo, "dry_run": dry, "async": False,
        }

    def _tools_list(self, rid, params, state):
        detail = params.get("detail", "params")
        if detail not in ("names", "params", "schema"):
            raise FakeToolError(E_INVALID_PARAMS, f"detail 取值不合法：{detail!r}",
                                data={"param": "detail"})
        names = self._visible(state)
        if detail == "names":
            return self._raw(rid, {"tools": sorted(names), "etag": "t1-fake",
                                  "count": len(names)})
        tools = [self._tool_entry(n) for n in names]
        return self._raw(rid, {"tools": tools, "etag": "t1-fake", "count": len(tools)})

    def _tools_call(self, rid, params, state):
        name = params.get("name")
        args = params.get("args") or {}
        dry_run = bool(params.get("dry_run", False))
        if not isinstance(name, str):
            raise FakeToolError(E_INVALID_PARAMS, "缺少工具名 name",
                                data={"param": "name"})
        if not isinstance(args, dict):
            raise FakeToolError(E_INVALID_PARAMS, "args 必须是对象",
                                data={"param": "args"})
        if name not in TOOL_CAPABILITY or name not in self._visible(state):
            raise FakeToolError(E_TOOL_NOT_VISIBLE,
                                f"工具不存在或当前会话不可见：{name}",
                                hint="调 tools.list 看可用工具", data={"name": name})
        if dry_run and not TOOL_DRY_RUN[name]:
            raise FakeToolError(E_INVALID_PARAMS,
                                f"{name} 不支持 dry_run（它是只读工具，本身就没有副作用）",
                                data={"param": "dry_run", "tool": name})

        handler = getattr(self, "_tool_" + name.replace(".", "_"), None)
        if handler is None:
            raise FakeToolError(E_TOOL_NOT_VISIBLE, f"假服务端未实现：{name}",
                                data={"name": name})
        return handler(rid, args, state, dry_run)

    # -- M1 只读工具 -------------------------------------------------------

    def _tool_scene_tree_get(self, rid, args, state, dry_run):
        depth = args.get("depth", 2)
        if isinstance(depth, bool) or not isinstance(depth, int):
            raise FakeToolError(E_INVALID_PARAMS, "depth 必须是整数", data={"param": "depth"})
        if depth < 0 or depth > 8:
            raise FakeToolError(E_INVALID_PARAMS, f"depth 超出范围 [0,8]：{depth}",
                                hint="depth 上限 8；越界不会夹取", data={"param": "depth"})
        limit = args.get("limit", 500)
        if isinstance(limit, bool) or not isinstance(limit, int):
            raise FakeToolError(E_INVALID_PARAMS, "limit 必须是整数", data={"param": "limit"})
        if limit < 1:
            raise FakeToolError(E_INVALID_PARAMS, f"limit 超出范围 [1,5000]：{limit}",
                                data={"param": "limit"})
        clamped = False
        if limit > 5000:
            limit, clamped = 5000, True

        root = state["root"]
        nodes = []

        def walk(h, level):
            if level > depth:
                return
            nodes.append(h)
            for child in self._children(state, h):
                walk(child, level + 1)

        walk(root, 0)
        matched = len(nodes)
        shown = nodes[:limit]
        model = self._scene(state)
        body = {
            "nodes": [{"handle": h, "path": self._path(state, h),
                       "type": model[h]["type"], "name": model[h]["name"]} for h in shown],
            "truncated": len(shown) < matched or clamped,
            "total_matched": matched,
            "root_path": self._path(state, root),
        }
        return self._ok(rid, body, undo_seq=None, dry_run=False)

    def _tool_scene_node_get(self, rid, args, state, dry_run):
        handle = args.get("handle")
        model = self._scene(state)
        if handle not in model:
            raise FakeToolError(E_STALE_HANDLE, f"句柄已失效：{handle}",
                                hint="用 scene.tree.get 或 scene.node.find 重新取句柄",
                                data={"handle": handle})
        node = model[handle]
        return self._ok(rid, {
            "handle": handle, "type": node["type"], "name": node["name"],
            "path": self._path(state, handle),
            "owner_path": self._path(state, state["root"]),
            "properties": dict(node["props"]),
            "children_count": len(self._children(state, handle)),
            "signals": [],
        }, undo_seq=None)

    def _tool_scene_node_find(self, rid, args, state, dry_run):
        model = self._scene(state)
        limit = args.get("limit", 20)
        if isinstance(limit, bool) or not isinstance(limit, int) or limit < 1:
            raise FakeToolError(E_INVALID_PARAMS, "limit 必须是正整数",
                                data={"param": "limit"})
        want_path = args.get("path")
        want_name = args.get("name")
        want_type = args.get("type")
        under = args.get("under")
        hits = []
        for h, node in sorted(model.items()):
            if want_path is not None and self._logical(state, h) != want_path:
                continue
            if want_name is not None and node["name"] != want_name:
                continue
            if want_type is not None and node["type"] != want_type:
                continue
            if under is not None and h != under and under not in self._subtree(state, h):
                continue
            hits.append(h)
        shown = hits[:limit]
        return self._ok(rid, {
            "matches": [{"handle": h, "path": self._path(state, h),
                         "type": model[h]["type"], "name": model[h]["name"]} for h in shown],
            "count": len(shown),
            "truncated": len(shown) < len(hits),
        }, undo_seq=None)

    def _tool_engine_classdb_describe(self, rid, args, state, dry_run):
        cls = args.get("class")
        if not isinstance(cls, str):
            raise FakeToolError(E_INVALID_PARAMS, "class 必须是字符串",
                                data={"param": "class"})
        return self._ok(rid, {"class": cls, "properties": [], "methods": [],
                              "signals": [], "constants": []}, undo_seq=None)

    def _tool_engine_info(self, rid, args, state, dry_run):
        return self._ok(rid, {"version": "4.8-beta", "build": "custom_build"},
                        undo_seq=None)

    def _tool_engine_stats(self, rid, args, state, dry_run):
        return self._ok(rid, {"fps": 60, "nodes": len(self._scene(state))}, undo_seq=None)

    def _tool_resource_info(self, rid, args, state, dry_run):
        return self._ok(rid, {"path": args.get("path"), "type": "Resource", "exists": True},
                        undo_seq=None)

    def _tool_resource_list(self, rid, args, state, dry_run):
        return self._ok(rid, {"entries": [], "count": 0}, undo_seq=None)

    def _tool_fs_read(self, rid, args, state, dry_run):
        return self._ok(rid, {"path": args.get("path"), "content": ""}, undo_seq=None)

    def _tool_render_screenshot(self, rid, args, state, dry_run):
        return self._ok(rid, {"bytes": 0, "width": 0, "height": 0}, undo_seq=None)

    # -- M3 写工具 ---------------------------------------------------------

    def _tool_scene_node_create(self, rid, args, state, dry_run):
        parent = args.get("parent")
        type_name = args.get("type")
        name = args.get("name")
        props = args.get("properties") or {}
        count = args.get("count", 1)
        model = self._scene(state)
        if parent is None:
            parent = state["root"]
        if parent not in model:
            raise FakeToolError(E_STALE_HANDLE, f"父句柄已失效：{parent}",
                                data={"handle": parent})
        if not isinstance(type_name, str) or not type_name:
            raise FakeToolError(E_INVALID_PARAMS, "type 必须是非空字符串",
                                data={"param": "type"})
        if isinstance(count, bool) or not isinstance(count, int) or count < 1 or count > 100:
            raise FakeToolError(E_INVALID_PARAMS, "count 应在 [1,100] 之间",
                                data={"param": "count"})
        coerced = self._coerce_props(props)

        # dry_run 不能改状态（docs/06 §3.3.3）：只产出计划，一个节点都不建。
        if dry_run:
            steps = self._create_steps(state, parent, type_name, count, coerced)
            plan = {"action_name": f"{AGENT_ACTION_PREFIX}新建 {type_name}",
                    "dry_run": True, "undo_available": True}
            if "steps_int" in self.defects:
                # 早期实现的 bug：steps 写成了整数
                plan["steps"] = len(steps)
                plan["step_count"] = len(steps)
            else:
                plan["steps"] = steps
                plan["step_count"] = len(steps)
            return self._ok(rid, plan, undo_seq=None, dry_run=True)

        handles, paths, warnings = [], [], []
        for i in range(count):
            handle = self._new_handle(state)
            wanted = name or type_name
            if count > 1:
                wanted = f"{wanted}{i + 1}"
            model[handle] = {
                "name": wanted, "type": type_name, "parent": parent,
                "index": len(self._children(state, parent)),
                "props": {"position": {"x": 0.0, "y": 0.0, "z": 0.0}},
            }
            model[handle]["props"].update(coerced)
            handles.append(handle)
            paths.append(self._path(state, handle))

        body = {"handles": handles, "paths": paths, "warnings": warnings}
        if "task_id_present" in self.defects:
            body["task_id"] = None
        seq = self._push_undo(state, f"{AGENT_ACTION_PREFIX}新建 {type_name}",
                              {"kind": "create", "handles": list(handles)})
        return self._ok(rid, body, undo_seq=seq)

    def _create_steps(self, state, parent, type_name, count, props):
        steps = [{"op": "keep_alive", "side": "do", "target": f"{type_name}#9123(游离)"}]
        parent_path = self._path(state, parent)
        steps.append({"op": "call", "side": "do", "target": parent_path,
                      "method": "add_child", "args": ["«new»"]})
        for key in props:
            steps.append({"op": "set_property", "side": "do", "target": "«new»",
                          "property": key, "value": _brief(props[key], 40)})
        steps.append({"op": "call", "side": "do", "target": parent_path,
                      "method": "add_child", "args": ["«new»"]})
        return steps

    def _tool_scene_node_set(self, rid, args, state, dry_run):
        handle = args.get("handle")
        props = args.get("properties")
        model = self._scene(state)
        if handle not in model:
            raise FakeToolError(E_STALE_HANDLE, f"句柄已失效：{handle}",
                                data={"handle": handle})
        if props is None:
            raise FakeToolError(E_INVALID_PARAMS, "缺少 properties",
                                data={"param": "properties"})
        if "accept_bad_property" in self.defects:
            new_props = props if isinstance(props, dict) else {}
        else:
            new_props = self._coerce_props(props)

        old_values = {}
        changed = []
        for key, value in new_props.items():
            old_values[key] = model[handle]["props"].get(key)
            changed.append(key)
            if not dry_run:
                model[handle]["props"][key] = value
        if dry_run:
            steps = [{"op": "set_property", "side": "do", "target": self._path(state, handle),
                      "property": k, "value": _brief(v, 40)} for k, v in new_props.items()]
            return self._ok(rid, {"action_name": f"{AGENT_ACTION_PREFIX}设置属性",
                                  "dry_run": True, "step_count": len(steps), "steps": steps,
                                  "undo_available": True}, undo_seq=None, dry_run=True)
        body = {"changed": changed, "old_values": old_values}
        seq = self._push_undo(state, f"{AGENT_ACTION_PREFIX}设置属性",
                              {"kind": "set", "handle": handle, "old": old_values})
        return self._ok(rid, body, undo_seq=seq)

    def _tool_scene_node_delete(self, rid, args, state, dry_run):
        handle = args.get("handle")
        include_children = args.get("include_children", True)
        model = self._scene(state)
        if handle not in model:
            raise FakeToolError(E_STALE_HANDLE, f"句柄已失效：{handle}",
                                data={"handle": handle})
        if handle == state["root"]:
            raise FakeToolError(E_PRECONDITION, "不能删除当前编辑场景的根节点",
                                hint="删根等于关场景；用 editor.scene.open",
                                data={"need": "non_root"})
        victims = self._subtree(state, handle) if include_children else [handle]
        snapshot = {h: dict(model[h]) for h in victims}
        removed_subtree = len(victims)
        if dry_run:
            steps = [{"op": "call", "side": "do", "target": self._path(state, handle),
                      "method": "remove_child", "args": []}]
            return self._ok(rid, {"action_name": f"{AGENT_ACTION_PREFIX}删除节点",
                                  "dry_run": True, "step_count": len(steps), "steps": steps,
                                  "undo_available": True}, undo_seq=None, dry_run=True)

        if include_children:
            for h in victims:
                model.pop(h, None)
        else:
            for child in self._children(state, handle):
                model[child]["parent"] = model[handle]["parent"]
            model.pop(handle, None)

        body = {"removed": 1, "removed_subtree_nodes": removed_subtree}
        seq = self._push_undo(state, f"{AGENT_ACTION_PREFIX}删除节点",
                              {"kind": "delete", "snapshot": snapshot})
        return self._ok(rid, body, undo_seq=seq)

    def _tool_scene_node_reparent(self, rid, args, state, dry_run):
        handle = args.get("handle")
        new_parent = args.get("new_parent")
        index = args.get("index", -1)
        model = self._scene(state)
        for label, value in (("handle", handle), ("new_parent", new_parent)):
            if value not in model:
                raise FakeToolError(E_STALE_HANDLE, f"{label} 句柄已失效：{value}",
                                    data={"handle": value})
        if handle == state["root"]:
            raise FakeToolError(E_PRECONDITION, "不能移动当前编辑场景的根节点",
                                data={"need": "non_root"})
        old_parent = model[handle]["parent"]
        old_index = model[handle]["index"]
        old_parent_path = self._path(state, old_parent)
        if dry_run:
            steps = [{"op": "call", "side": "do", "target": self._path(state, handle),
                      "method": "reparent", "args": [self._path(state, new_parent), True]}]
            return self._ok(rid, {"action_name": f"{AGENT_ACTION_PREFIX}移动节点",
                                  "dry_run": True, "step_count": len(steps), "steps": steps,
                                  "undo_available": True}, undo_seq=None, dry_run=True)
        kids = self._children(state, new_parent)
        model[handle]["parent"] = new_parent
        model[handle]["index"] = len(kids) if index < 0 else index
        seq = self._push_undo(state, f"{AGENT_ACTION_PREFIX}移动 {model[handle]['name']}",
                              {"kind": "reparent", "handle": handle,
                               "parent": old_parent, "index": old_index})
        return self._ok(rid, {"old_parent_path": old_parent_path, "old_index": old_index},
                        undo_seq=seq)

    def _tool_scene_signal_connect(self, rid, args, state, dry_run):
        handle = args.get("handle")
        signal_name = args.get("signal")
        target = args.get("target")
        method = args.get("method")
        model = self._scene(state)
        for label, value in (("handle", handle), ("target", target)):
            if value not in model:
                raise FakeToolError(E_STALE_HANDLE, f"{label} 句柄已失效：{value}",
                                    data={"handle": value})
        if not isinstance(signal_name, str) or not signal_name:
            raise FakeToolError(E_INVALID_PARAMS, "signal 必须是非空字符串",
                                data={"param": "signal"})
        if not isinstance(method, str) or not method:
            raise FakeToolError(E_INVALID_PARAMS, "method 必须是非空字符串",
                                data={"param": "method"})
        key = (handle, signal_name, target, method)
        if key in state["connections"] and dry_run is False:
            raise FakeToolError(E_CONFLICT, "这个信号连接已经存在",
                                hint="重新读取状态后重试", data={"conflict": "already_connected"})
        if dry_run:
            steps = [{"op": "call", "side": "do", "target": self._path(state, handle),
                      "method": "connect", "args": [signal_name]}]
            return self._ok(rid, {"action_name": f"{AGENT_ACTION_PREFIX}连接信号 {signal_name}",
                                  "dry_run": True, "step_count": len(steps), "steps": steps,
                                  "undo_available": True}, undo_seq=None, dry_run=True)
        state["connections"].add(key)
        body = {"connection": {"signal": signal_name, "method": method,
                              "target": self._path(state, target)}}
        seq = self._push_undo(state, f"{AGENT_ACTION_PREFIX}连接信号 {signal_name}",
                              {"kind": "connect", "key": key})
        return self._ok(rid, body, undo_seq=seq)

    def _tool_editor_undo(self, rid, args, state, dry_run):
        steps = args.get("steps", 1)
        agent_only = args.get("agent_only", True)
        if isinstance(steps, bool) or not isinstance(steps, int) or steps < 1 or steps > 100:
            raise FakeToolError(E_INVALID_PARAMS, "steps 应在 [1,100] 之间",
                                data={"param": "steps"})
        stack = state["undo"]
        undone, names = 0, []
        for _ in range(steps):
            idx = None
            for i in range(len(stack) - 1, -1, -1):
                if not agent_only or stack[i]["name"].startswith(AGENT_ACTION_PREFIX):
                    idx = i
                    break
            if idx is None:
                break
            rec = stack.pop(idx)
            self._apply_inverse(state, rec)
            undone += 1
            names.append(rec["name"])
        return self._ok(rid, {"undone": undone, "action_names": names}, undo_seq=None)

    def _tool_editor_selection_get(self, rid, args, state, dry_run):
        return self._ok(rid, {"nodes": []}, undo_seq=None)

    def _tool_editor_scene_open(self, rid, args, state, dry_run):
        path = args.get("path")
        if not isinstance(path, str) or not path.startswith("res://"):
            raise FakeToolError(-32008, "只允许 res:// 与 user://",
                                hint="不接受 .. 穿越、绝对路径、符号链接逃逸",
                                data={"param": "path"})
        if not dry_run:
            raise FakeToolError(E_CONFLICT, "假服务端不真的打开场景",
                                data={"param": "path"})
        return self._ok(rid, {"root_handle": None, "path": path, "dirty": False,
                              "dry_run": True, "exists": True,
                              "currently_open": True, "will_close_unsaved": False},
                        undo_seq=None, dry_run=True)

    def _tool_fs_write(self, rid, args, state, dry_run):
        if dry_run:
            steps = [{"op": "call", "side": "do", "target": args.get("path"),
                      "method": "store_string", "args": []}]
            return self._ok(rid, {"action_name": f"{AGENT_ACTION_PREFIX}写文件",
                                  "dry_run": True, "step_count": len(steps), "steps": steps,
                                  "undo_available": True}, undo_seq=None, dry_run=True)
        return self._ok(rid, {"bytes_written": 0}, undo_seq=None)

    def _tool_resource_reimport(self, rid, args, state, dry_run):
        if dry_run:
            return self._ok(rid, {"action_name": f"{AGENT_ACTION_PREFIX}重新导入",
                                  "dry_run": True, "step_count": 1,
                                  "steps": [{"op": "call", "side": "do",
                                             "target": args.get("path"),
                                             "method": "reimport", "args": []}],
                                  "undo_available": False}, undo_seq=None, dry_run=True)
        return self._ok(rid, {"reimported": 0}, undo_seq=None)

    # -- 撤销记录 ----------------------------------------------------------

    def _push_undo(self, state, name, payload):
        """登记一条撤销记录，返回它的序号（1 起，单调递增）。

        defect[undo_seq_zero] 故意回 0：这正是契约禁止的做法（0 会被误读成"第 0 步"）。
        """
        rec = {"name": name}
        rec.update(payload)
        state["undo"].append(rec)
        if "undo_seq_zero" in self.defects:
            return 0
        return len(state["undo"])

    def _apply_inverse(self, state, rec):
        model = self._scene(state)
        kind = rec["kind"]
        if kind == "create":
            for h in rec["handles"]:
                model.pop(h, None)
        elif kind == "delete":
            model.update(rec["snapshot"])
        elif kind == "set":
            for key, value in (rec["old"] or {}).items():
                if rec["handle"] in model:
                    if value is None:
                        model[rec["handle"]]["props"].pop(key, None)
                    else:
                        model[rec["handle"]]["props"][key] = value
        elif kind == "reparent":
            if rec["handle"] in model:
                model[rec["handle"]]["parent"] = rec["parent"]
                model[rec["handle"]]["index"] = rec["index"]
        elif kind == "connect":
            state["connections"].discard(rec["key"])


# --- 工具元数据表（照抄 specs/tools/scene.toml）--------------------------------

def _p(name, ptype, required, description, **extra):
    item = {"name": name, "type": ptype, "required": required, "description": description}
    item.update(extra)
    return item


TOOL_CAPABILITY = {
    "scene.tree.get": "scene.read",
    "scene.node.get": "scene.read",
    "scene.node.find": "scene.read",
    "engine.classdb.describe": "engine.read",
    "engine.info": "engine.read",
    "engine.stats": "engine.read",
    "resource.info": "resource.read",
    "resource.list": "resource.read",
    "fs.read": "fs.read",
    "render.screenshot": "render.read",
    "scene.node.create": "scene.write",
    "scene.node.delete": "scene.write",
    "scene.node.set": "scene.write",
    "scene.node.reparent": "scene.write",
    "scene.signal.connect": "scene.write",
    "editor.undo": "editor.undo",
    "editor.selection.get": "editor.select",
    "editor.scene.open": "editor.scene",
    "fs.write": "resource.write",
    "resource.reimport": "resource.write",
}

TOOL_TIER = {
    "scene.tree.get": "T1", "scene.node.get": "T1", "scene.node.find": "T1",
    "engine.classdb.describe": "T1", "engine.info": "T1", "engine.stats": "T1",
    "resource.info": "T1", "resource.list": "T1", "fs.read": "T1",
    "render.screenshot": "T2",
    "scene.node.create": "T1", "scene.node.delete": "T1", "scene.node.set": "T1",
    "scene.node.reparent": "T1", "scene.signal.connect": "T2",
    "editor.undo": "T1", "editor.selection.get": "T1", "editor.scene.open": "T2",
    "fs.write": "T2", "resource.reimport": "T2",
}

TOOL_UNDO = {name: name in UNDOABLE_WRITE_TOOLS for name in TOOL_CAPABILITY}
TOOL_DRY_RUN = {
    "scene.node.create": True, "scene.node.delete": True, "scene.node.set": True,
    "scene.node.reparent": True, "scene.signal.connect": True,
    "editor.scene.open": True, "fs.write": True, "resource.reimport": True,
}

TOOL_PARAMS = {
    "scene.tree.get": [_p("root", "handle", False, "从哪个节点开始遍历"),
                       _p("depth", "int", False, "向下展开的层数", default=2, min=0, max=8),
                       _p("limit", "int", False, "最多返回节点数", default=500, min=1,
                          max=5000, clamp=True),
                       _p("filter", "object", False, "只返回匹配的节点")],
    "scene.node.get": [_p("handle", "handle", True, "节点句柄"),
                       _p("properties", "array", False, "只取这些属性"),
                       _p("include_defaults", "bool", False, "连默认值一起返回", default=False)],
    "scene.node.find": [_p("path", "string", False, "节点绝对路径"),
                        _p("name", "string", False, "节点名（精确匹配）"),
                        _p("type", "string", False, "类名或基类名"),
                        _p("under", "handle", False, "只在这个子树里找"),
                        _p("limit", "int", False, "最多返回匹配数", default=20, min=1, max=1000)],
    "engine.classdb.describe": [_p("class", "string", True, "类名"),
                                _p("detail", "enum", False, "只取哪一类成员", default="properties",
                                   values=["properties", "methods", "signals", "constants", "all"]),
                                _p("include_inherited", "bool", False, "包含继承来的成员",
                                   default=True)],
    "scene.node.create": [_p("parent", "handle", False, "父节点句柄"),
                          _p("type", "string", True, "要创建的类名"),
                          _p("name", "string", False, "节点名"),
                          _p("properties", "object", False, "创建后立即设置的属性"),
                          _p("owner", "handle", False, "设置 owner"),
                          _p("count", "int", False, "批量创建同名节点数", default=1, min=1,
                             max=100)],
    "scene.node.set": [_p("handle", "handle", True, "目标节点"),
                       _p("properties", "object", True, "属性名 → 新值")],
    "scene.node.delete": [_p("handle", "handle", True, "要删的节点"),
                          _p("include_children", "bool", False, "false = 只删自己",
                             default=True),
                          _p("confirm", "string", False, "删超过 10 个节点时的确认 token")],
    "scene.node.reparent": [_p("handle", "handle", True, "要移动的节点"),
                            _p("new_parent", "handle", True, "新父节点"),
                            _p("index", "int", False, "在新父下的位置", default=-1,
                               min=-1, max=1000000),
                            _p("keep_global_transform", "bool", False, "世界坐标不变",
                               default=True)],
    "scene.signal.connect": [_p("handle", "handle", True, "发出信号的节点"),
                             _p("signal", "string", True, "信号名"),
                             _p("target", "handle", True, "接收方法所在的对象"),
                             _p("method", "string", True, "目标方法名"),
                             _p("flags", "int", False, "ConnectFlags", default=0, min=0,
                                max=15)],
    "editor.undo": [_p("steps", "int", False, "撤销几步", default=1, min=1, max=100),
                    _p("agent_only", "bool", False, "只撤 agent 的历史", default=True)],
    "editor.selection.get": [],
    "editor.scene.open": [_p("path", "path", True, "res:// 下的 .tscn 路径"),
                          _p("reload", "bool", False, "重新从磁盘加载", default=False)],
}


# ===========================================================================
# 契约断言（真引擎与假服务端共用）
# ===========================================================================


def open_write_session(host, port, caps=None):
    ws = WSClient(host, port, timeout=15.0)
    ws.connect()
    rpc = JsonRpcClient(ws, default_timeout_ms=30000)
    hello = rpc.call("agent.hello", _hello_params(EDITOR_WRITE_CAPS if caps is None else caps))
    return ws, rpc, hello


def _group_a_visibility(c: Checker, host, port, rpc_w, rpc_r, hello_w):
    """A：写档的可见性（能力位 → tools.list 是 agent 推断能力边界的唯一来源）。"""
    caps = (hello_w or {}).get("capabilities") or []
    c.ok("scene.write" in caps, "A1 写档 hello 授予 scene.write", "含 scene.write", caps,
         "specs/capabilities.toml [profiles.editor]")
    c.ok("editor.undo" in caps, "A2 写档 hello 授予 editor.undo", "含 editor.undo", caps,
         "specs/capabilities.toml [profiles.editor]")
    c.ok(len(caps) >= 12, "A3 写档授予 12 个能力位", ">= 12 个", caps,
         "specs/capabilities.toml [profiles.editor]")

    ok, listing = rpc_w.try_call("tools.list", {"detail": "params"})
    entries = (listing or {}).get("tools") or []
    names = [e.get("name") for e in entries if isinstance(e, dict)]
    c.eq(len(entries), (listing or {}).get("count"),
         "A4 tools.list 的 count == tools 数组长度", "specs/protocol.toml tools.list")
    c.eq((listing or {}).get("count"), 20,
         "A5 写档可见工具数 == 20（只读 10 + 写 10）", "真机实测差集，specs/tools/*.toml")

    for name in WRITE_ONLY_TOOLS:
        c.ok(name in names, f"A6 写工具可见：{name}", "在 tools.list 里里", names[:3],
             "specs/protocol.toml tool 可见性")
    for name in READ_ONLY_TOOLS:
        c.ok(name in names, f"A7 只读工具在写档仍可见：{name}", "在 tools.list 里", names[:3],
             "specs/capabilities.toml [profiles.editor] 含只读能力位")

    by_name = {e.get("name"): e for e in entries if isinstance(e, dict)}
    missing_tier = [n for n in WRITE_ONLY_TOOLS
                    if by_name.get(n, {}).get("tier") not in TIER_VALUES]
    c.ok(not missing_tier, "A8 每个写工具都有合法 tier", "T1/T2/T3", missing_tier,
         "specs/tools/scene.toml tier 字段")

    undo_true = [n for n in UNDOABLE_WRITE_TOOLS if by_name.get(n, {}).get("undo") is not True]
    c.ok(not undo_true, "A9 5 个写工具 undo==true", "全部 true", undo_true,
         "specs/tools/scene.toml undo = true")
    dry_true = [n for n in UNDOABLE_WRITE_TOOLS
                if by_name.get(n, {}).get("dry_run") is not True]
    c.ok(not dry_true, "A10 5 个写工具 dry_run==true", "全部 true", dry_true,
         "specs/tools/scene.toml dry_run = true")

    # 只读会话：看不见写工具，调用要 -32005 而不是 -32601
    ok, listing_r = rpc_r.try_call("tools.list", {"detail": "names"})
    names_r = (listing_r or {}).get("tools") or []
    c.eq(len(names_r), 10, "A11 只读会话可见工具数 == 10", "真机实测 + 能力位过滤")
    c.ok("scene.node.create" not in names_r,
         "A12 只读会话看不见写工具 scene.node.create", "不在 tools.list 里", names_r,
         "specs/capabilities.toml [profiles.read-only]")
    ok, res = call_tool(rpc_r, "scene.node.create", {"type": "Node3D"})
    c.ok((not ok and isinstance(res, RpcError) and res.code == E_TOOL_NOT_VISIBLE),
         "A13 只读会话调写工具 → -32005 tool_not_visible",
         {"code": E_TOOL_NOT_VISIBLE}, _describe(ok, res),
         "specs/protocol.toml: 能力位不足不泄露工具清单")


def _group_b_scene_open(c: Checker, rpc_w):
    """B：editor.scene.open（只用 dry_run，避免真的把场景切走）。"""
    ok, res = call_tool(rpc_w, "editor.scene.open", {"path": "res://main.tscn"},
                        dry_run=True)
    if not c.ok(ok, "B1 editor.scene.open(dry_run) 成功", "ok=true", _describe(ok, res),
                "specs/tools/scene.toml editor.scene.open"):
        return
    body = (res or {}).get("result") or {}
    c.eq((res or {}).get("dry_run"), True, "B2 信封 dry_run == true", "specs/protocol.toml tools.call")
    c.ok(str(body.get("path", "")).startswith("res://"),
         "B3 result.path 是 res:// 路径", "res://…", body.get("path"),
         "specs/tools/scene.toml editor.scene.open param type = path")
    c.ok(isinstance(body.get("path"), str) and body["path"].endswith(".tscn"),
         "B4 result.path 以 .tscn 结尾", "xxx.tscn", body.get("path"),
         "specs/tools/scene.toml editor.scene.open")
    c.ok("root_handle" in body, "B5 result 含 root_handle 键", "键存在", sorted(body.keys()),
         "specs/tools/scene.toml editor.scene.open returns")
    c.ok(body.get("root_handle") is None, "B6 dry_run 时 root_handle 为 null",
         None, body.get("root_handle"), "dry_run 不真的打开场景")
    c.ok(isinstance(body.get("dirty"), bool), "B7 result.dirty 是 bool",
         "bool", body.get("dirty"), "specs/tools/scene.toml editor.scene.open returns")


def _group_c_create(c: Checker, rpc_w):
    """C：scene.node.create（含 dry_run 计划一致性、属性初始化、批量、重名）。"""
    ok, base = tree_get(rpc_w)
    baseline_names = set(_names((base or {}).get("nodes"))) if ok else set()

    # C1-C4：dry_run 计划形状（§3.3.3）
    ok_dry, dry = call_tool(rpc_w, "scene.node.create",
                            {"type": "Node3D", "name": f"{TEST_PREFIX}Dry",
                             "properties": {"position": [0, 2, 0]}}, dry_run=True)
    plan = (dry or {}).get("result") or {}
    dry_action = plan.get("action_name")
    if c.ok(ok_dry, "C1 create(dry_run) 成功", "ok=true", _describe(ok_dry, dry),
            "docs/06 §3.3.3"):
        c.eq((dry or {}).get("dry_run"), True, "C2 dry_run 信封标记", True,
             "specs/protocol.toml tools.call")
        c.ok(isinstance(plan.get("steps"), list), "C3 dry_run 的 steps 是数组",
             "list", type(plan.get("steps")).__name__, "docs/06 §3.3.3（早期实现写成整数是 bug）")
        c.eq(plan.get("step_count"), len(plan.get("steps") or []),
             "C4 step_count == len(steps)", "docs/06 §3.3.3")
        bad = _bad_paths([s.get("target") for s in (plan.get("steps") or [])
                          if isinstance(s, dict) and isinstance(s.get("target"), str)
                          and s.get("target", "").startswith("/")])
        c.ok(not bad, "C5 dry_run 计划里的 target 是逻辑路径", "无 @ 实例号", bad,
             "docs/06 §3.3.1 + §3.3.3")
        c.ok(isinstance(plan.get("action_name"), str)
             and plan["action_name"].startswith(AGENT_ACTION_PREFIX),
             "C6 dry_run 的 action_name 带 [agent] 前缀", AGENT_ACTION_PREFIX + "…",
             plan.get("action_name"), "undo/undo_seam.h 前缀契约")
        c.ok("undo_available" in plan, "C7 dry_run 计划含 undo_available",
             "键存在", sorted(plan.keys()), "docs/06 §3.3.3")
        c.ok((dry or {}).get("undo_seq") is None, "C8 dry_run 的 undo_seq 为 null",
             None, (dry or {}).get("undo_seq"),
             "specs/protocol.toml：undo_seq=null 表示无可撤销步骤，不是 0")

    ok_after, after = tree_get(rpc_w)
    c.eq(len(_walk((after or {}).get("nodes"))),
         len(_walk((base or {}).get("nodes"))),
         "C9 dry_run 不改变场景（节点数不变）", "docs/06 §3.3.3：计划不改状态")

    # C10-C18：真执行
    ok_c, res = call_tool(rpc_w, "scene.node.create",
                          {"type": "Node3D", "name": f"{TEST_PREFIX}A",
                           "properties": {"position": [0, 2, 0]}})
    if not c.ok(ok_c, "C10 create 成功", "ok=true", _describe(ok_c, res),
                "specs/tools/scene.toml scene.node.create"):
        return None, baseline_names, dry_action
    body = (res or {}).get("result") or {}
    handles = body.get("handles")
    paths = body.get("paths")
    c.ok(isinstance(handles, list) and len(handles) == 1,
         "C11 handles 是长度 1 的数组", "[handle]", handles,
         "specs/tools/scene.toml create returns = [handles, paths, warnings]")
    c.ok(isinstance(paths, list) and len(paths) == len(handles or []),
         "C12 paths 与 handles 同长", "同长", {"paths": paths, "handles": handles},
         "specs/tools/scene.toml create returns")
    c.ok(isinstance(body.get("warnings"), list), "C13 warnings 是数组", "list",
         body.get("warnings"), "specs/tools/scene.toml create returns")
    c.ok("task_id" not in body,
         "C14 create 结果不含 task_id（M4 前不返回恒 null 字段）", "无 task_id",
         sorted(body.keys()), "specs/tools/scene.toml create [[tool.returns]] notes")
    bad = _bad_paths(paths or [])
    c.ok(not bad, "C15 create 返回的 path 是逻辑路径（不含 @ 实例号）",
         "形如 /root/Main/T3ProbeA", bad, "docs/06 §3.3.1")
    seq = (res or {}).get("undo_seq")
    c.ok(isinstance(seq, int) and not isinstance(seq, bool) and seq > 0,
         "C16 写工具信封 undo_seq 是整数且 > 0", "int > 0", seq,
         "specs/protocol.toml tools.call result = [ok,result,undo_seq,ms,dry_run]")

    handle = (handles or [None])[0]
    ok_t, tree = tree_get(rpc_w)
    c.ok(ok_t and _find_by_name((tree or {}).get("nodes"), f"{TEST_PREFIX}A") is not None,
         "C17 新节点出现在 scene.tree.get 里", "能查到", _names((tree or {}).get("nodes"))[:8],
         "docs/06 §3.3.1：读工具与写工具同一套路径")
    ok_g, got = node_get(rpc_w, handle)
    pos = ((got or {}).get("properties") or {}).get("position")
    c.ok(isinstance(pos, dict) and pos.get("x") == 0 and pos.get("y") == 2 and pos.get("z") == 0,
         "C18 create 的 properties 生效（[0,2,0] → Vector3）",
         {"x": 0, "y": 2, "z": 0}, pos, "docs/06 §3.3.2 属性值编码表")

    # C19：dry_run 计划与真执行一致（同一串登记代码 → action_name 必然相同）。
    # 刻意用**和 dry_run 完全相同的参数**再执行一次：动作名一样才说明两者同源。
    ok_cmp, res_cmp = call_tool(rpc_w, "scene.node.create",
                                {"type": "Node3D", "name": f"{TEST_PREFIX}Dry",
                                 "properties": {"position": [0, 2, 0]}})
    ok_u, undone = call_tool(rpc_w, "editor.undo", {"steps": 1, "agent_only": True})
    names_undone = ((undone or {}).get("result") or {}).get("action_names") or []
    if c.ok(ok_cmp and ok_u, "C19a 真执行 create 后撤销成功", "两步都 ok",
            [_describe(ok_cmp, res_cmp), _describe(ok_u, undone)],
            "specs/tools/scene.toml editor.undo"):
        c.ok(bool(names_undone) and names_undone[0] == dry_action,
             "C19b dry_run 的 action_name == 真执行产生的动作名",
             dry_action, names_undone,
             "docs/06 §3.3.3：计划与真执行是同一串登记代码")

    # C20：批量 count=3
    ok_b, res_b = call_tool(rpc_w, "scene.node.create",
                            {"type": "Node3D", "name": f"{TEST_PREFIX}Batch", "count": 3})
    body_b = (res_b or {}).get("result") or {}
    c.ok(ok_b and isinstance(body_b.get("handles"), list) and len(body_b["handles"]) == 3,
         "C20 count=3 批量创建返回 3 个句柄", 3,
         (body_b.get("handles") if ok_b else _describe(ok_b, res_b)),
         "specs/tools/scene.toml create param count 默认 1 / max 100")

    # C21：非法类型 → -32602
    ok_bad, bad_res = call_tool(rpc_w, "scene.node.create", {"type": "NotAClass"})
    c.ok(not ok_bad and isinstance(bad_res, RpcError) and bad_res.code == E_INVALID_PARAMS,
         "C21 create 传非法类名 → -32602", E_INVALID_PARAMS, _describe(ok_bad, bad_res),
         "specs/protocol.toml [params] 越界/非法一律 reject")

    # C22：重名自动加序号 + warnings 里有 renamed
    ok_d1, r1 = call_tool(rpc_w, "scene.node.create",
                          {"type": "Node3D", "name": f"{TEST_PREFIX}Dup"})
    ok_d2, r2 = call_tool(rpc_w, "scene.node.create",
                          {"type": "Node3D", "name": f"{TEST_PREFIX}Dup"})
    warns = ((r2 or {}).get("result") or {}).get("warnings") or []
    c.ok(ok_d1 and ok_d2 and any(isinstance(w, dict) and w.get("kind") == "renamed"
                                 for w in warns),
         "C22 重名时自动加序号并在 warnings 报 renamed", "warnings 含 kind=renamed", warns,
         "specs/tools/scene.toml create param name 描述")

    return handle, baseline_names, dry_action


def _group_j_paths(c: Checker, rpc_w):
    """J：路径契约（§3.3.1）—— 这是最有价值的回归断言，因为实例号每次启动都变。"""
    ok, tree = tree_get(rpc_w)
    if not c.ok(ok, "J1 scene.tree.get 成功", "ok=true", _describe(ok, tree),
                "specs/tools/scene.toml scene.tree.get"):
        return
    paths = _paths(tree.get("nodes"))
    bad = _bad_paths(paths)
    c.ok(not bad, "J2 tree.get 的所有 path 都是逻辑路径（不含 @ 实例号）",
         "全部形如 /root/Main/Box", bad[:5], "docs/06 §3.3.1")
    c.ok(all(isinstance(p, str) and p.startswith("/root/") for p in paths),
         "J3 tree.get 的 path 都以 /root/ 开头", "/root/…", paths[:3],
         "docs/06 §3.3.1")
    c.ok(not _bad_paths([tree.get("root_path")]), "J4 tree.get 的 root_path 是逻辑路径",
         "/root/Main", tree.get("root_path"), "docs/06 §3.3.1")

    ok, node = find_node(rpc_w, "/root/Main/Group")
    if c.ok(ok and node is not None, "J5 scene.node.find 按路径能查到节点",
            "找到 /root/Main/Group", (node or _describe(ok, None)),
            "specs/tools/scene.toml scene.node.find"):
        c.ok(not _bad_paths([node.get("path")]), "J6 find 返回的 path 是逻辑路径",
             "/root/Main/Group", node.get("path"), "docs/06 §3.3.1")
        ok_g, got = node_get(rpc_w, node.get("handle"))
        c.ok(ok_g and not _bad_paths([(got or {}).get("path")]),
             "J7 scene.node.get 返回的 path 是逻辑路径",
             "/root/Main/Group", (got or {}).get("path"), "docs/06 §3.3.1")

    # 句柄与路径一一对应：tree.get 里每个 handle 的 path 必须能被 find 复现
    mismatch = []
    for item in _walk(tree.get("nodes"))[:6]:
        ok_f, found = find_node(rpc_w, item.get("path"))
        if not ok_f or found is None or found.get("handle") != item.get("handle"):
            mismatch.append((item.get("path"), item.get("handle"),
                             (found or {}).get("handle")))
    c.ok(not mismatch, "J8 tree.get 的 path → find → 同一个 handle（路径与句柄不漂移）",
         "全部 round-trip 一致", mismatch, "docs/06 §3.3.1：handle 是唯一可靠引用")


def _group_k_undo_seq(c: Checker, rpc_w):
    """K：undo_seq 的语义（null 而不是 0）。"""
    ok, res = call_tool(rpc_w, "scene.tree.get", {"depth": 0})
    c.ok(ok and (res or {}).get("undo_seq") is None,
         "K1 只读工具的 undo_seq 为 null（不是 0）", None,
         (res or {}).get("undo_seq") if ok else _describe(ok, res),
         "specs/protocol.toml：0 会被误读成第 0 步")


def _group_d_set(c: Checker, rpc_w, handle):
    """D：scene.node.set（属性值编码 §3.3.2 + 错误形状）。"""
    if handle is None:
        c.ok(False, "D0 前置：需要一个可用句柄", "create 成功", "create 失败，跳过 D 组",
             "docs/06 §3.3.2")
        return
    ok, res = call_tool(rpc_w, "scene.node.set",
                        {"handle": handle, "properties": {"position": [1, 5, 2]}})
    body = (res or {}).get("result") or {}
    if not c.ok(ok, "D1 set 接受数组形式的 Vector3", "ok=true", _describe(ok, res),
                "docs/06 §3.3.2"):
        return
    ok_g, got = node_get(rpc_w, handle)
    pos = ((got or {}).get("properties") or {}).get("position")
    c.ok(isinstance(pos, dict) and (pos.get("x"), pos.get("y"), pos.get("z")) == (1, 5, 2),
         "D2 数组形式的值真的写进去了", (1, 5, 2), pos, "docs/06 §3.3.2")
    c.ok(isinstance(body.get("old_values"), dict), "D3 set 返回 old_values 对象",
         "dict", body.get("old_values"), "specs/tools/scene.toml set returns")
    c.ok(body.get("old_values", {}).get("position") == {"x": 0, "y": 2, "z": 0},
         "D4 old_values 是设置前的旧值", {"x": 0, "y": 2, "z": 0},
         body.get("old_values", {}).get("position"), "specs/tools/scene.toml set returns")
    c.ok(isinstance(body.get("changed"), list) and "position" in body.get("changed", []),
         "D5 changed 数组含 position", "含 position", body.get("changed"),
         "specs/tools/scene.toml set returns")
    seq = (res or {}).get("undo_seq")
    c.ok(isinstance(seq, int) and not isinstance(seq, bool) and seq > 0,
         "D6 set 的 undo_seq 是整数且 > 0", "int > 0", seq,
         "specs/protocol.toml tools.call")

    ok, res = call_tool(rpc_w, "scene.node.set",
                        {"handle": handle, "properties": {"position": {"x": 3, "y": 0, "z": -1}}})
    ok_g, got = node_get(rpc_w, handle)
    pos = ((got or {}).get("properties") or {}).get("position")
    c.ok(ok and isinstance(pos, dict) and (pos.get("x"), pos.get("z")) == (3, -1),
         "D7 set 接受对象形式 {x,y,z}", {"x": 3, "z": -1},
         pos if ok else _describe(ok, res), "docs/06 §3.3.2")

    ok_bad, err = call_tool(rpc_w, "scene.node.set",
                            {"handle": handle, "properties": {"position": {"q": 1}}})
    c.ok(not ok_bad and isinstance(err, RpcError) and err.code == E_INVALID_PARAMS,
         "D8 set 传 {\"q\":1} → -32602（表外形状不做隐式转换）",
         E_INVALID_PARAMS, _describe(ok_bad, err), "docs/06 §3.3.2")
    data = (err.data or {}) if isinstance(err, RpcError) else {}
    c.ok(data.get("expected") is not None, "D9 错误 data 里有 expected（引擎类型名）",
         '"expected": "Vector3"', data, "docs/06 §3.3.2：带 data.expected")
    c.ok(data.get("got") is not None or "got" in data, "D10 错误 data 里有 got（收到的类型）",
         '"got": …', data, "docs/06 §3.3.2：带 data.got")
    c.ok(data.get("property") == "position", "D11 错误 data.property == position",
         "position", data.get("property"), "docs/06 §3.3.2：带 data.property")

    ok_np, err_np = call_tool(rpc_w, "scene.node.set", {"handle": handle})
    c.ok(not ok_np and isinstance(err_np, RpcError) and err_np.code == E_INVALID_PARAMS,
         "D12 set 缺必填 properties → -32602", E_INVALID_PARAMS,
         _describe(ok_np, err_np), "specs/tools/scene.toml set required=true")

    ok_sh, err_sh = call_tool(rpc_w, "scene.node.set", {"handle": 999999,
                                                       "properties": {"position": [0, 0, 0]}})
    c.ok(not ok_sh and isinstance(err_sh, RpcError) and err_sh.code == E_STALE_HANDLE,
         "D13 set 用不存在的句柄 → -32006 stale_handle", E_STALE_HANDLE,
         _describe(ok_sh, err_sh), "specs/tools/scene.toml set errors 含 stale_handle")


def _group_f_reparent(c: Checker, rpc_w, handle):
    """F：scene.node.reparent（old_parent_path 必须是逻辑路径）。"""
    ok, group = find_node(rpc_w, "/root/Main/Group")
    if handle is None or not c.ok(ok and group is not None,
                                  "F0 前置：找到 Group 节点", "Group 存在",
                                  "找不到 /root/Main/Group",
                                  "specs/tools/scene.toml scene.node.reparent"):
        return
    ok, res = call_tool(rpc_w, "scene.node.reparent",
                        {"handle": handle, "new_parent": group.get("handle"),
                         "keep_global_transform": True})
    body = (res or {}).get("result") or {}
    if not c.ok(ok, "F1 reparent 成功", "ok=true", _describe(ok, res),
                "specs/tools/scene.toml scene.node.reparent"):
        return
    c.ok(not _bad_paths([body.get("old_parent_path")]),
         "F2 old_parent_path 是逻辑路径（不含 @ 实例号）", "/root/Main",
         body.get("old_parent_path"), "docs/06 §3.3.1")
    c.ok(isinstance(body.get("old_index"), int), "F3 old_index 是整数", "int",
         body.get("old_index"), "specs/tools/scene.toml reparent returns")
    seq = (res or {}).get("undo_seq")
    c.ok(isinstance(seq, int) and seq > 0, "F4 reparent 的 undo_seq > 0", "int > 0", seq,
         "specs/protocol.toml tools.call")
    ok_t, tree = tree_get(rpc_w)
    target = _find_by_name((tree or {}).get("nodes"), f"{TEST_PREFIX}A")
    c.ok(ok_t and target is not None
         and str(target.get("path", "")).startswith("/root/Main/Group/"),
         "F5 reparent 后节点路径挂在 Group 下", "/root/Main/Group/T3ProbeA",
         (target or {}).get("path"), "specs/tools/scene.toml scene.node.reparent")


def _group_g_signal(c: Checker, rpc_w, handle):
    """G：scene.signal.connect（+ 重复连接是 conflict，+ 撤销后可再连）。"""
    if handle is None:
        c.ok(False, "G0 前置：需要一个可用句柄", "create 成功", "create 失败，跳过 G 组",
             "specs/tools/scene.toml scene.signal.connect")
        return
    args = {"handle": handle, "signal": "tree_entered", "target": handle,
            "method": "queue_free"}
    ok, res = call_tool(rpc_w, "scene.signal.connect", args)
    body = (res or {}).get("result") or {}
    if not c.ok(ok, "G1 signal.connect 成功", "ok=true", _describe(ok, res),
                "specs/tools/scene.toml scene.signal.connect"):
        return
    c.ok("connection" in body, "G2 返回 connection 对象", "键存在", sorted(body.keys()),
         "specs/tools/scene.toml signal.connect returns")
    seq = (res or {}).get("undo_seq")
    c.ok(isinstance(seq, int) and seq > 0, "G3 signal.connect 的 undo_seq > 0",
         "int > 0", seq, "specs/protocol.toml tools.call")

    ok_dup, err = call_tool(rpc_w, "scene.signal.connect", args)
    c.ok(not ok_dup and isinstance(err, RpcError) and err.code == E_CONFLICT,
         "G4 重复连接同一信号 → -32014 conflict", E_CONFLICT, _describe(ok_dup, err),
         "specs/tools/scene.toml signal.connect errors 含 conflict")

    ok_u, undone = call_tool(rpc_w, "editor.undo", {"steps": 1, "agent_only": True})
    c.ok(ok_u, "G5 撤销信号连接成功", "ok=true", _describe(ok_u, undone),
         "specs/tools/scene.toml editor.undo")
    ok_again, res_again = call_tool(rpc_w, "scene.signal.connect", args)
    c.ok(ok_again, "G6 撤销后同一信号能再次连接（证明撤销真的断开了连接）",
         "ok=true", _describe(ok_again, res_again),
         "docs/07：撤销必须真的回滚状态，不是只写日志")


def _group_h_undo(c: Checker, rpc_w, baseline_names):
    """H：editor.undo（单步 / 多步 / agent_only / 复原）。"""
    # 造 3 个动作：create → set → connect
    ok1, r1 = call_tool(rpc_w, "scene.node.create",
                        {"type": "Node3D", "name": f"{TEST_PREFIX}U"})
    handle = (((r1 or {}).get("result") or {}).get("handles") or [None])[0]
    ok2, r2 = call_tool(rpc_w, "scene.node.set",
                        {"handle": handle, "properties": {"visible": False}})
    ok3, r3 = call_tool(rpc_w, "scene.signal.connect",
                        {"handle": handle, "signal": "tree_entered",
                         "target": handle, "method": "queue_free"})
    if not c.ok(ok1 and ok2 and ok3, "H1 造 3 个可撤销动作都成功", "ok=true",
                [_describe(ok1, r1), _describe(ok2, r2), _describe(ok3, r3)],
                "specs/protocol.toml tools.call"):
        return

    ok0, err0 = call_tool(rpc_w, "editor.undo", {"steps": 0})
    c.ok(not ok0 and isinstance(err0, RpcError) and err0.code == E_INVALID_PARAMS,
         "H2 editor.undo steps=0 → -32602", E_INVALID_PARAMS, _describe(ok0, err0),
         "specs/tools/scene.toml editor.undo param steps min=1")

    ok, res = call_tool(rpc_w, "editor.undo", {"steps": 3, "agent_only": True})
    body = (res or {}).get("result") or {}
    if not c.ok(ok, "H3 多步撤销 steps=3 成功", "ok=true", _describe(ok, res),
                "specs/tools/scene.toml editor.undo"):
        return
    c.eq(body.get("undone"), 3, "H4 一次撤销 3 个动作（undone == 3）",
         "specs/tools/scene.toml editor.undo returns = [undone, action_names]")
    names = body.get("action_names") or []
    c.ok(isinstance(names, list) and len(names) == 3, "H5 action_names 是长度 3 的数组",
         "3 个动作名", names, "specs/tools/scene.toml editor.undo returns")
    c.ok(all(isinstance(n, str) and n.startswith(AGENT_ACTION_PREFIX) for n in names),
         "H6 agent_only=true 只撤 [agent] 前缀的动作", "全部带前缀", names,
         "undo/undo_seam.h 前缀契约 + specs/tools/scene.toml agent_only")

    ok_t, tree = tree_get(rpc_w)
    after = set(_names((tree or {}).get("nodes")))
    c.ok(f"{TEST_PREFIX}U" not in after, "H7 撤销后新建的节点消失", "不在了",
         sorted(after), "docs/07：撤销回滚状态")

    # 单步
    ok1, r1 = call_tool(rpc_w, "scene.node.create",
                        {"type": "Node3D", "name": f"{TEST_PREFIX}One"})
    ok, res = call_tool(rpc_w, "editor.undo", {"steps": 1})
    c.ok(ok and ((res or {}).get("result") or {}).get("undone") == 1,
         "H8 单步撤销 undone == 1", 1, _describe(ok, res),
         "specs/tools/scene.toml editor.undo")
    ok_t, tree = tree_get(rpc_w)
    c.ok(f"{TEST_PREFIX}One" not in set(_names((tree or {}).get("nodes"))),
         "H9 单步撤销后节点消失", "不在了", _names((tree or {}).get("nodes"))[:8],
         "docs/07：撤销回滚状态")

    # agent_only 必须能跳过用户历史：这里只能验证"没有用户历史时不会误撤 agent 的"
    ok, res = call_tool(rpc_w, "editor.undo", {"steps": 1, "agent_only": False})
    c.ok(ok, "H10 agent_only=false 也能执行（不报错）", "ok=true", _describe(ok, res),
         "specs/tools/scene.toml editor.undo param agent_only")


def _group_e_delete(c: Checker, rpc_w):
    """E：scene.node.delete（removed / removed_subtree_nodes / 撤销复原）。"""
    ok_p, rp = call_tool(rpc_w, "scene.node.create",
                         {"type": "Node3D", "name": f"{TEST_PREFIX}Tree"})
    parent = (((rp or {}).get("result") or {}).get("handles") or [None])[0]
    if not c.ok(ok_p, "E1 造一个父节点成功", "ok=true", _describe(ok_p, rp),
                "specs/tools/scene.toml scene.node.create"):
        return
    for i in range(3):
        call_tool(rpc_w, "scene.node.create",
                  {"type": "Node3D", "name": f"{TEST_PREFIX}Leaf{i}", "parent": parent})

    ok_t, tree = tree_get(rpc_w)
    before = len(_walk((tree or {}).get("nodes")))

    ok, res = call_tool(rpc_w, "scene.node.delete", {"handle": parent})
    body = (res or {}).get("result") or {}
    if not c.ok(ok, "E2 删除含子树的节点成功", "ok=true", _describe(ok, res),
                "specs/tools/scene.toml scene.node.delete"):
        return
    c.eq(body.get("removed"), 1, "E3 removed == 1（删了 1 个节点）",
         "specs/tools/scene.toml delete returns")
    c.eq(body.get("removed_subtree_nodes"), 4,
         "E4 removed_subtree_nodes == 4（父 + 3 个子）",
         "specs/tools/scene.toml delete returns")
    seq = (res or {}).get("undo_seq")
    c.ok(isinstance(seq, int) and seq > 0, "E5 delete 的 undo_seq > 0", "int > 0", seq,
         "specs/protocol.toml tools.call")

    ok_t, tree = tree_get(rpc_w)
    after = len(_walk((tree or {}).get("nodes")))
    c.eq(after, before - 4, "E6 删除后节点数减少 4", "specs/tools/scene.toml scene.node.delete")

    # E7：dry_run 删除必须不改状态，且能对非根节点产出计划
    ok_s, rs = call_tool(rpc_w, "scene.node.create",
                         {"type": "Node3D", "name": f"{TEST_PREFIX}Scratch"})
    scratch = (((rs or {}).get("result") or {}).get("handles") or [None])[0]
    ok_dr, dry = call_tool(rpc_w, "scene.node.delete", {"handle": scratch},
                           dry_run=True)
    c.ok(ok_dr, "E7 delete 支持 dry_run", "ok=true", _describe(ok_dr, dry),
         "specs/tools/scene.toml delete dry_run=true")
    ok_t, tree_dry = tree_get(rpc_w)
    c.ok(ok_t and _find_by_name((tree_dry or {}).get("nodes"),
                                f"{TEST_PREFIX}Scratch") is not None,
         "E7b dry_run 删除不改状态（节点还在）", "节点仍在",
         _names((tree_dry or {}).get("nodes"))[:8], "docs/06 §3.3.3：计划不改状态")
    # 这个 scratch 节点留着，交给 L 组收尾撤销

    ok_u, undone = call_tool(rpc_w, "editor.undo", {"steps": 1})
    ok_t, tree2 = tree_get(rpc_w)
    c.ok(ok_u and len(_walk((tree2 or {}).get("nodes"))) == before,
         "E8 撤销删除后节点数复原", before,
         len(_walk((tree2 or {}).get("nodes"))), "docs/07：删除必须整体可撤销")
    names2 = set(_names((tree2 or {}).get("nodes")))
    c.ok(f"{TEST_PREFIX}Tree" in names2 and all(f"{TEST_PREFIX}Leaf{i}" in names2
                                               for i in range(3)),
         "E9 撤销删除后父与 3 个子都回来了", "4 个名字都在", sorted(names2),
         "docs/07：撤销恢复节点、owner 与 index")


def _group_l_cleanup(c: Checker, rpc_w, baseline_names):
    """L：收尾——把测试造的东西全部撤掉，场景回到基线。"""
    for _ in range(60):
        ok, res = call_tool(rpc_w, "editor.undo", {"steps": 1, "agent_only": True})
        if not ok:
            c.ok(False, "L1 收尾撤销成功", "ok=true", _describe(ok, res),
                 "specs/tools/scene.toml editor.undo")
            return
        if ((res or {}).get("result") or {}).get("undone") == 0:
            break
    ok_t, tree = tree_get(rpc_w)
    leftovers = [n for n in _names((tree or {}).get("nodes"))
                 if isinstance(n, str) and n.startswith(TEST_PREFIX)]
    c.ok(not leftovers, "L1 收尾后没有测试残留节点", "无 " + TEST_PREFIX + "*", leftovers,
         "测试必须自己收尸，否则下一次跑就不干净")
    final = set(_names((tree or {}).get("nodes")))
    c.ok(baseline_names.issubset(final), "L2 场景回到基线（fixture 的节点都在）",
         sorted(baseline_names), sorted(final), "tests/fixtures/main.tscn")


def run_contract_suite(host: str, port: int, c: Checker) -> None:
    """真引擎与假服务端共用的那一套断言。"""
    ws_w = ws_r = None
    try:
        ws_w, rpc_w, hello_w = open_write_session(host, port)
        ws_r, rpc_r, _hello_r = open_write_session(host, port, caps=READ_ONLY_CAPS)
    except (WSError, OSError) as e:
        c.ok(False, "握手：建立写档 + 只读档两条连接", "两条都连上",
             f"{type(e).__name__}: {e}", "specs/protocol.toml [connection] max_peers=4")
        for ws in (ws_w, ws_r):
            if ws is not None:
                try:
                    ws.close()
                except Exception:  # noqa: BLE001
                    pass
        return

    try:
        def group(title, fn, *args):
            if not c.quiet:
                print(f"\n-- {title} --")
            try:
                fn(*args)
            except Exception as e:  # noqa: BLE001 - 单组崩了不该让整轮失去意义
                c.ok(False, f"{title}：未抛异常", "正常返回", f"{type(e).__name__}: {e}")

        group("A 写档可见性", _group_a_visibility, c, host, port, rpc_w, rpc_r, hello_w)
        group("J 路径契约", _group_j_paths, c, rpc_w)
        group("K undo_seq 语义", _group_k_undo_seq, c, rpc_w)
        group("B editor.scene.open", _group_b_scene_open, c, rpc_w)

        handle = None
        baseline_names = set()
        try:
            ok, base = tree_get(rpc_w)
            baseline_names = set(_names((base or {}).get("nodes"))) if ok else set()
            handle, baseline_names, _dry = _group_c_create(c, rpc_w)
        except Exception as e:  # noqa: BLE001
            c.ok(False, "C 组：未抛异常", "正常返回", f"{type(e).__name__}: {e}")

        if not c.quiet:
            print("\n-- D scene.node.set --")
        try:
            _group_d_set(c, rpc_w, handle)
        except Exception as e:  # noqa: BLE001
            c.ok(False, "D 组：未抛异常", "正常返回", f"{type(e).__name__}: {e}")

        if not c.quiet:
            print("\n-- F scene.node.reparent --")
        try:
            _group_f_reparent(c, rpc_w, handle)
        except Exception as e:  # noqa: BLE001
            c.ok(False, "F 组：未抛异常", "正常返回", f"{type(e).__name__}: {e}")

        if not c.quiet:
            print("\n-- G scene.signal.connect --")
        try:
            _group_g_signal(c, rpc_w, handle)
        except Exception as e:  # noqa: BLE001
            c.ok(False, "G 组：未抛异常", "正常返回", f"{type(e).__name__}: {e}")

        if not c.quiet:
            print("\n-- H editor.undo --")
        try:
            _group_h_undo(c, rpc_w, baseline_names)
        except Exception as e:  # noqa: BLE001
            c.ok(False, "H 组：未抛异常", "正常返回", f"{type(e).__name__}: {e}")

        if not c.quiet:
            print("\n-- E scene.node.delete --")
        try:
            _group_e_delete(c, rpc_w)
        except Exception as e:  # noqa: BLE001
            c.ok(False, "E 组：未抛异常", "正常返回", f"{type(e).__name__}: {e}")

        if not c.quiet:
            print("\n-- L 收尾复原 --")
        try:
            _group_l_cleanup(c, rpc_w, baseline_names)
        except Exception as e:  # noqa: BLE001
            c.ok(False, "L 组：未抛异常", "正常返回", f"{type(e).__name__}: {e}")
    finally:
        for ws in (ws_w, ws_r):
            if ws is not None:
                try:
                    ws.close()
                except Exception:  # noqa: BLE001
                    pass


# ===========================================================================
# --self-test：假服务端 + 负向对照
# ===========================================================================

# 每个缺陷单独开一台假服务端，断言"某条具体断言确实变红"。
# 必须一次只开一个缺陷——缺陷叠在一起会互相遮盖。
NEGATIVE_CONTROL_CASES = {
    "path_real": ("J2 tree.get 的所有 path 都是逻辑路径（不含 @ 实例号）",
                  "把 path 回成引擎真实路径（含 @EditorNode@ 实例号）"),
    "steps_int": ("C3 dry_run 的 steps 是数组",
                  "把 steps 回成整数（早期实现就是这么错的）"),
    "accept_bad_property": ("D8 set 传 {\"q\":1} → -32602（表外形状不做隐式转换）",
                            "静默接受不符合 §3.3.2 的形状"),
    "task_id_present": ("C14 create 结果不含 task_id（M4 前不返回恒 null 字段）",
                        "返回一个恒为 null 的 task_id"),
    "undo_seq_zero": ("C16 写工具信封 undo_seq 是整数且 > 0",
                      "把 undo_seq 回成 0 而不是正整数"),
}


def _run_negative_control(c: Checker) -> None:
    for defect, (needle, why) in NEGATIVE_CONTROL_CASES.items():
        bad = FakeServer(handler=M3Handler(defects={defect})).start()
        neg = Checker(f"负向对照[{defect}]", quiet=True)
        try:
            run_contract_suite("127.0.0.1", bad.port, neg)
        finally:
            bad.stop()
        failed = "\n".join(neg.failures)
        c.ok(needle in failed,
             f"负向对照[{defect}]：`{needle}` 断言确实会红",
             f"该断言失败（{why}）",
             "该断言仍然 PASS —— 说明它证明不了任何东西",
             "负向对照的用途：证明断言不是恒真")


def run_self_test() -> int:
    print("=" * 72)
    print("M3 契约 self-test（假服务端，不依赖引擎）")
    print("=" * 72)
    c = Checker("self-test")

    with FakeServer(handler=M3Handler()) as srv:
        run_contract_suite("127.0.0.1", srv.port, c)
        if srv.error is not None:
            c.ok(False, "契约套件：假服务端无内部异常", "无异常", repr(srv.error),
                 "假服务端的 bug 不能算成引擎的 bug")

    _run_negative_control(c)
    return c.summary()


def run_against_engine(host: str, port: int) -> int:
    print("=" * 72)
    print(f"M3 契约验收（真引擎 {host}:{port}，需要 --agent-write 起）")
    print("=" * 72)
    c = Checker("真引擎")
    run_contract_suite(host, port, c)
    return c.summary()


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(
        description="M3 契约验收（默认连真引擎；--self-test 用假服务端跑同一套断言）")
    ap.add_argument("--self-test", action="store_true",
                    help="不依赖引擎：假服务端 + 负向对照")
    ap.add_argument("--host", default="127.0.0.1", help="引擎地址（默认 127.0.0.1）")
    ap.add_argument("--port", type=int, default=4141, help="引擎 agent 端口（默认 4141）")
    args = ap.parse_args(argv)

    if args.self_test:
        return run_self_test()
    return run_against_engine(args.host, args.port)


if __name__ == "__main__":
    started = time.monotonic()
    rc = main()
    print(f"\n（耗时 {time.monotonic() - started:.1f}s）")
    sys.exit(rc)