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
import tomllib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from ws_client import (  # noqa: E402 - 先插 sys.path 再导入
    ConnectionClosed,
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

# 能力位清单**从 specs/capabilities.toml 读**，不写死。
#
# 为什么：写死清单的断言会随里程碑"红一次、然后被人把数字改大"，最后退化成
# "记录当前实现"的镜像。2026-11-16 就踩过一次：`fs.write` 加进 [profiles.editor]
# 之后，测试里那份手抄清单没跟着加，于是会话没申请 fs.write → 工具被隐藏 →
# A5/A6/A8 三条全红，而引擎完全正确。真相只有一份，在 specs 里。
#
# 读不到就直接失败（SystemExit），**不静默回退到内置清单**——回退会让这个坑
# 重新变成一个"看起来在跑、其实在校验旧清单"的假绿灯。
_REPO = Path(__file__).resolve().parents[2]
_SPEC_CAPS = _REPO / "specs" / "capabilities.toml"


def _load_profile(profile: str) -> list:
    """读 [profiles.<profile>].capabilities 的原始顺序。"""
    try:
        with _SPEC_CAPS.open("rb") as f:
            doc = tomllib.load(f)
        caps = doc["profiles"][profile]["capabilities"]
    except (OSError, KeyError, tomllib.TOMLDecodeError) as e:
        raise SystemExit(
            f"读不到 {_SPEC_CAPS} 的 [profiles.{profile}]：{type(e).__name__}: {e}\n"
            f"  测试的能力位清单以 specs/capabilities.toml 为唯一真相，"
            f"不接受写死副本。") from e
    return list(caps)


# specs/capabilities.toml [profiles.read-only]（真机实测 7 个）
READ_ONLY_CAPS = _load_profile("read-only")

# specs/capabilities.toml [profiles.editor]（真机实测 15 个 = 7 读 + 8 写）
# 假服务端也用它当"这台假引擎能授予的上限"，与真引擎的两层授予模型一致。
EDITOR_WRITE_CAPS = _load_profile("editor")

# 写档比只读档多出来的、本测试**确实要断言可见**的工具（2026-11-16 真机实测过的 10 个）。
# 注意：这是"已知集"，不是"全集"——15 个能力位里还有 editor_ui.* 那 19 个工具，
# 它们不在这份单子里，因为本套件不测它们的语义。所以断言一律写成
# `known <= set(实际可见)`（允许更多），绝不写 `tool_count == 20`：
# 每加一批工具就把等号断言弄红一次，而工具变多是正常的。
WRITE_ONLY_TOOLS = [
    "editor.scene.open",
    "editor.selection.get",
    "editor.undo",
    "editor.redo",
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
NON_UNDO_WRITE_TOOLS = ["editor.scene.open", "editor.selection.get", "editor.undo",
                        "editor.redo"]

TIER_VALUES = {"T1", "T2", "T3"}

# 撤销动作名前缀是**契约**（specs/tools/scene.toml editor.undo 的 agent_only 判定依据，
# 定义在 engine/modules/agenthost/undo/undo_seam.h）。写成 "agent:" 会让 agent 撤不动自己做的事。
AGENT_ACTION_PREFIX = "[agent] "

# 假服务端认可的 Node 子类（真机是 ClassDB 反查）。C21 用它验证"非法类名 → -32602"。
KNOWN_NODE_CLASSES = frozenset({
    "Node", "Node2D", "Node3D", "Control", "Sprite2D", "MeshInstance3D",
    "Camera3D", "CharacterBody3D", "RigidBody3D", "StaticBody3D",
    "Area3D", "CollisionShape3D", "Label", "Button", "Timer",
})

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
E_INTERNAL = -32603
E_CAPABILITY_DENIED = -32003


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

    def __init__(self, title: str, quiet: bool = False, real: bool = False):
        self.title = title
        self.quiet = quiet
        # real=True 表示"这一轮连的是真引擎"。xfail 只在真引擎轮次里放宽，
        # 假服务端轮次必须严格（见 xfail 的三种走法）。
        self.real = real
        self.passed = 0
        self.warned = 0
        self.xfailed = 0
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

    def xfail(self, cond, name: str, expected=None, actual=None, ref: str = "",
              reason: str = "") -> bool:
        """已知缺陷标记：断言按契约写对了，但引擎侧还没修。

        三种走法（取决于 cond 与当前是不是真引擎）：

        | 当前 | cond | 结果 |
        |------|------|------|
        | 假服务端 | 任何 | 等同于 ok(cond)：假服务端是"照着契约写的参照实现"，
        |          |      | 它必须过。这才证明断言本身写对了。 |
        | 真引擎   | False | XFAIL：缺陷仍在，不算失败但打印并计数 |
        | 真引擎   | True  | XPASS：**判红**，逼人回来删掉这个标记 |

        为什么 XPASS 要判红：expected-fail 一旦能"自动转绿"，就会永久留在这里，
        半年后没人知道它当初为什么打上。让它红一次，是提醒"引擎修好了，把标记删掉"。

        不要用它掩盖"实现还没写"：那种情况应该让断言直接红（诚实变红）。
        它只用于"契约已冻结、引擎侧有独立修复单元在跑"的窗口期。
        """
        if not self.real:
            return self.ok(cond, name, expected, actual, ref)
        if not cond:
            self.xfailed += 1
            if not self.quiet:
                print(f"  XFAIL {name}")
                if reason:
                    print(f"        原因 {reason}")
                print(f"        期望 {_brief(expected)}")
                print(f"        实际 {_brief(actual)}")
                if ref:
                    print(f"        契约 {ref}")
            return False
        self.failures.append(name)
        if not self.quiet:
            print(f"  XPASS {name}（缺陷已修复 —— 请删掉 xfail 标记，改用 ok）")
            if ref:
                print(f"        契约 {ref}")
        return True

    def summary(self) -> int:
        print()
        print("-" * 72)
        print(f"{self.title}：通过 {self.passed}  失败 {len(self.failures)}  "
              f"警告 {self.warned}  已知缺陷(XFAIL) {self.xfailed}")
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


def call_tool(rpc: JsonRpcClient, name: str, args=None, dry_run=None, timeout_ms=None,
              confirm=None):
    """调一个工具，返回 (ok, payload)。payload 成功时是结果信封，失败时是 RpcError。

    ``confirm`` 是确认门签发的那张票（-32012 回包里的 data.confirm_token）。
    它属于 **tools.call 这一层**，不能塞进 args ——工具的参数校验会把多出来的
    键当无效参数拒掉。
    """
    params = {"name": name, "args": args if args is not None else {}}
    if dry_run is not None:
        params["dry_run"] = dry_run
    if confirm is not None:
        params["confirm"] = confirm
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
            state["redo"] = []
            state["connections"] = set()
            # 已经"发给过本会话"的句柄（全局约定第 4 条：not_found 与 stale_handle
            # 的判据就是它）。只有工具返回过某个句柄，客户端才可能合法地拿回来用。
            state["issued"] = set()
        return state["nodes"]

    @staticmethod
    def _issue(state, handles):
        """登记句柄"发出去过"。所有把 handle 写进返回值的工具都要过这里。"""
        for h in handles:
            if isinstance(h, int) and not isinstance(h, bool):
                state["issued"].add(h)
        return handles

    def _resolve(self, state, handle, label="handle"):
        """句柄解析，严格区分两种失败（specs/tools/scene.toml 全局约定第 4 条）。

        发过但对象没了 → stale_handle(-32006)：世界变了，重新读场景再决定。
        从没发过       → not_found(-32007)：你在编句柄，回头重取。
        合成一个码会让 agent 两类完全不同的自纠动作变成同一个。
        """
        model = self._scene(state)
        if handle is None:
            raise FakeToolError(E_INVALID_PARAMS, f"缺少 {label}",
                                data={"param": label})
        if isinstance(handle, bool) or not isinstance(handle, int):
            raise FakeToolError(E_INVALID_PARAMS, f"{label} 必须是整数句柄",
                                data={"param": label, "got": type(handle).__name__})
        if handle in model:
            return model[handle]
        if "handle_never_issued_as_stale" in self.defects:
            # 修复前的行为：不管发没发过，一律回 stale_handle（这就是被测断言要抓的）。
            raise FakeToolError(E_STALE_HANDLE, f"{label} 已失效：{handle}",
                                hint="用 scene.tree.get 或 scene.node.find 重新取句柄",
                                data={"handle": handle})
        if handle in state["issued"]:
            raise FakeToolError(E_STALE_HANDLE, f"{label} 已失效：{handle}",
                                hint="对象已经不在树上了；用 scene.tree.get 重新读场景",
                                data={"handle": handle})
        raise FakeToolError(
            E_NOT_FOUND, f"句柄从未发给本会话：{handle}",
            hint="句柄只能来自本次会话的工具返回；不要自己编，也不要从别的会话抄",
            data={"handle": handle})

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
        requested = params.get("requested_capabilities")
        if requested is None:
            # 不带请求 = 拿启动档全部（specs/capabilities.toml "启动档 × 请求档"）
            granted = list(EDITOR_WRITE_CAPS)
        else:
            if not isinstance(requested, list) or not all(
                    isinstance(x, str) for x in requested):
                raise FakeToolError(
                    E_INVALID_PARAMS, "requested_capabilities 必须是字符串数组",
                    data={"param": "requested_capabilities"})
            # 超出上限 → 整条 hello 失败，**不做部分授予**（同上 spec 两节）
            missing = [c for c in requested if c not in EDITOR_WRITE_CAPS]
            if missing:
                raise FakeToolError(
                    E_CAPABILITY_DENIED, "申请的能力位超出启动层上限",
                    hint="去掉这些位，或用带 --agent-write 的进程",
                    data={"missing": missing})
            granted = list(requested)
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
        self._issue(state, shown)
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
        node = self._resolve(state, handle)
        self._issue(state, [handle])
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
        self._issue(state, shown)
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
        self._resolve(state, parent, "parent")
        if not isinstance(type_name, str) or not type_name:
            raise FakeToolError(E_INVALID_PARAMS, "type 必须是非空字符串",
                                data={"param": "type"})
        if type_name not in KNOWN_NODE_CLASSES:
            # 真机是 ClassDB 反查失配：specs/tools/scene.toml create 的 errors 含 invalid_params
            raise FakeToolError(E_INVALID_PARAMS, f"ClassDB 里没有类 {type_name!r}",
                                hint="用 engine.classdb.describe 先确认类名",
                                data={"param": "type", "expected": "Node 的子类",
                                      "got": type_name})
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
            # 同级重名：真机会自动加序号并在 warnings 里报 renamed
            # （specs/tools/scene.toml create 的 name 描述：重名不报错，改名并提示）
            taken = {model[h]["name"] for h in self._children(state, parent)}
            if wanted in taken:
                base = wanted
                n = 2
                while f"{base}{n}" in taken:
                    n += 1
                actual = f"{base}{n}"
                warnings.append({"kind": "renamed", "requested": wanted,
                                 "actual": actual})
                wanted = actual
            model[handle] = {
                "name": wanted, "type": type_name, "parent": parent,
                "index": len(self._children(state, parent)),
                "props": {"position": {"x": 0.0, "y": 0.0, "z": 0.0}},
            }
            model[handle]["props"].update(coerced)
            handles.append(handle)
            paths.append(self._path(state, handle))

        self._issue(state, handles)
        body = {"handles": handles, "paths": paths, "warnings": warnings}
        if "task_id_present" in self.defects:
            body["task_id"] = None
        seq = self._push_undo(state, f"{AGENT_ACTION_PREFIX}新建 {type_name}",
                              {"kind": "create", "handles": list(handles),
                               "snapshot": {h: dict(model[h]) for h in handles}})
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
        self._resolve(state, handle)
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
                              {"kind": "set", "handle": handle, "old": old_values,
                               "new": dict(new_props)})
        return self._ok(rid, body, undo_seq=seq)

    def _tool_scene_node_delete(self, rid, args, state, dry_run):
        # >10 节点的确认门同样由真 dispatcher 强制（ctx.confirmed），假服务端不模拟；
        # 真引擎断言见 test_m3 E 组（删 >10 节点 → -32012 + token → 带票重试 ok）。
        handle = args.get("handle")
        include_children = args.get("include_children", True)
        model = self._scene(state)
        self._resolve(state, handle)
        if handle == state["root"]:
            raise FakeToolError(E_PRECONDITION, "不能删除当前编辑场景的根节点",
                                hint="删根等于关场景；用 editor.scene.open",
                                data={"need": "non_root"})
        victims = self._subtree(state, handle) if include_children else [handle]
        snapshot = {h: dict(model[h]) for h in victims}
        # 三个数必须满足 removed == len(removed_nodes) + removed_subtree_nodes
        # （specs/tools/scene.toml scene.node.delete [[tool.returns]] notes）。
        target_path = self._path(state, handle)
        target_type = model[handle]["type"]
        removed_total = len(victims)
        removed_descendants = removed_total - 1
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

        body = {
            "removed": removed_total,
            "removed_nodes": [{"handle": handle, "path": target_path, "type": target_type}],
            "removed_subtree_nodes": removed_descendants,
        }
        if "delete_removed_object" in self.defects:
            # 修复前的 bug：removed 被填成了节点对象（客户端按 int 解析会崩）
            body["removed"] = {"handle": handle, "path": target_path, "type": target_type}
        seq = self._push_undo(state, f"{AGENT_ACTION_PREFIX}删除节点",
                              {"kind": "delete", "snapshot": snapshot})
        return self._ok(rid, body, undo_seq=seq)

    def _tool_scene_node_reparent(self, rid, args, state, dry_run):
        handle = args.get("handle")
        new_parent = args.get("new_parent")
        index = args.get("index", -1)
        model = self._scene(state)
        for label, value in (("handle", handle), ("new_parent", new_parent)):
            self._resolve(state, value, label)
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
                               "parent": old_parent, "index": old_index,
                               "new_parent": new_parent,
                               "new_index": model[handle]["index"]})
        return self._ok(rid, {"old_parent_path": old_parent_path, "old_index": old_index},
                        undo_seq=seq)

    def _tool_scene_signal_connect(self, rid, args, state, dry_run):
        handle = args.get("handle")
        signal_name = args.get("signal")
        target = args.get("target")
        method = args.get("method")
        model = self._scene(state)
        for label, value in (("handle", handle), ("target", target)):
            self._resolve(state, value, label)
        if not isinstance(signal_name, str) or not signal_name:
            raise FakeToolError(E_INVALID_PARAMS, "signal 必须是非空字符串",
                                data={"param": "signal"})
        if not isinstance(method, str) or not method:
            raise FakeToolError(E_INVALID_PARAMS, "method 必须是非空字符串",
                                data={"param": "method"})
        key = (handle, signal_name, target, method)
        if key in state["connections"] and dry_run is False:
            if "signal_conflict_internal" in self.defects:
                # 修复前的行为：重复连接由引擎 UndoRedo 在 commit 时报 internal_error。
                # agent 会把它当成"引擎内部故障"去重试，而不是"这个连接已经存在"。
                raise FakeToolError(E_INTERNAL, "无法连接信号（内部错误）",
                                    hint="重试或换条路",
                                    data={"signal": signal_name})
            raise FakeToolError(E_CONFLICT, "这个信号连接已经存在",
                                hint="重新读取状态后重试", data={"conflict": "already_connected"})
        if dry_run:
            steps = [{"op": "call", "side": "do", "target": self._path(state, handle),
                      "method": "connect", "args": [signal_name]}]
            return self._ok(rid, {"action_name": f"{AGENT_ACTION_PREFIX}连接信号 {signal_name}",
                                  "dry_run": True, "step_count": len(steps), "steps": steps,
                                  "undo_available": True}, undo_seq=None, dry_run=True)
        state["connections"].add(key)
        self._issue(state, [handle, target])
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
            state["redo"].append(rec)
            undone += 1
            names.append(rec["name"])
        return self._ok(rid, {"undone": undone, "action_names": names}, undo_seq=None)

    def _tool_editor_redo(self, rid, args, state, dry_run):
        steps = args.get("steps", 1)
        agent_only = args.get("agent_only", True)
        if isinstance(steps, bool) or not isinstance(steps, int) or steps < 1 or steps > 100:
            raise FakeToolError(E_INVALID_PARAMS, "steps 应在 [1,100] 之间",
                                data={"param": "steps"})
        stack = state["redo"]
        redone, names = 0, []
        for _ in range(steps):
            idx = None
            for i in range(len(stack) - 1, -1, -1):
                if not agent_only or stack[i]["name"].startswith(AGENT_ACTION_PREFIX):
                    idx = i
                    break
            if idx is None:
                break
            rec = stack.pop(idx)
            self._apply_forward(state, rec)
            state["undo"].append(rec)
            redone += 1
            names.append(rec["name"])
        return self._ok(rid, {"redone": redone, "action_names": names}, undo_seq=None)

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
        # 确认门（覆盖已存在文件 → -32012）由**真 dispatcher** 强制：它签发 token、
        # 校验后置 ctx.confirmed，工具只在 !ctx.confirmed 时拦。这个假服务端没有
        # 文件系统模型（bytes_written 恒 0），无法判定"已存在"，故不模拟该门；
        # 覆盖/批量删除的确认路径由真引擎断言覆盖（test_m4 覆盖写、test_m3 E 组 >10 节点）。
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
        # 新动作会截断 redo 分支，和真实 UndoRedo 一致。
        state["redo"] = []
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

    def _apply_forward(self, state, rec):
        model = self._scene(state)
        kind = rec["kind"]
        if kind == "create":
            model.update(rec["snapshot"])
        elif kind == "delete":
            for h in rec["snapshot"]:
                model.pop(h, None)
        elif kind == "set":
            for key, value in (rec["new"] or {}).items():
                if rec["handle"] in model:
                    model[rec["handle"]]["props"][key] = value
        elif kind == "reparent":
            if rec["handle"] in model:
                model[rec["handle"]]["parent"] = rec["new_parent"]
                model[rec["handle"]]["index"] = rec["new_index"]
        elif kind == "connect":
            state["connections"].add(rec["key"])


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
    "editor.redo": "editor.redo",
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
    "editor.undo": "T1", "editor.redo": "T1", "editor.selection.get": "T1", "editor.scene.open": "T2",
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
    # confirm 不是工具参数：它是 tools.call 的信封层参数（params.confirm），
    # 由 dispatcher 签发/校验后置 ctx.confirmed，工具侧不声明它（specs/tools/scene.toml）。
    "scene.node.delete": [_p("handle", "handle", True, "要删的节点"),
                          _p("include_children", "bool", False, "false = 只删自己",
                             default=True)],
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
    "editor.redo": [_p("steps", "int", False, "重做几步", default=1, min=1, max=100),
                    _p("agent_only", "bool", False, "只重做 agent 的历史", default=True)],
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

