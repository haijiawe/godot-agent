#!/usr/bin/env python3
"""test_m1.py — M1 契约验收（一套断言，两种跑法）。

两种跑法：
  python tests/integration/test_m1.py --self-test   假服务端，不依赖引擎（无引擎环境的回归网）
  python tests/integration/test_m1.py --port 4141   连真引擎（由 run_engine.py 起）

为什么同一套断言跑两遍：
  真引擎模式下断言证明"引擎对"；--self-test 模式下**同一个函数**证明"断言本身对"。
  如果为假服务端另写一套宽松断言，那套断言就会慢慢漂移，最后什么也证明不了。
  再加一层负向对照（故意违约的假服务端），证明这些断言真的会红——
  一条永远 PASS 的断言等于没有断言。

断言依据是**冻结契约**，不是当前实现：
  1. tools.list 的 detail 默认 "params" → 对象数组（每项 name/summary/capability/tier/
     params[{name,type,required,description,(default,min,max),(values),(clamp)}]/undo/dry_run/async），
     count == len(tools)；"names" → 字符串数组；带上次 etag → {"unchanged": true}。
  2. 只读会话申请 ["scene.read","engine.read"] 后恰好 4 个工具：
     scene.tree.get / scene.node.get / scene.node.find / engine.classdb.describe
     （前三个要 scene.read，最后一个要 engine.read——这是能力位过滤，不是 bug）。
  3. 参数越界报 -32602 且**不夹取**；limit 是唯一例外（夹取 + truncated=true）。
  4. 引擎把"恰好是整数"的浮点归一化成 INT：请求 id=42，回包 id 必须是 42（JSON 原文也是 42）。
  5. 工具名猜错 / 能力位不足 → -32005 tool_not_visible；只有"RPC 方法不存在"才是 -32601。
  6. hello.engine 是 Engine::get_version_info() 的原样透传，版本串在 engine.string。
"""

from __future__ import annotations

import argparse
import json
import re
import sys

# Windows 控制台默认代码页 936(GBK)，打印 ⊇ / «» / µ 这类字符会抛
# UnicodeEncodeError 并让脚本以 1 退出——看起来像"测试失败"，其实是编码问题。
# 强制把标准输出/错误切到 UTF-8：测试结果不该取决于控制台设置。
for _stream in (sys.stdout, sys.stderr):
    try:
        _stream.reconfigure(encoding="utf-8")
    except (AttributeError, OSError):
        pass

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
# 契约常量（改这些就是在改契约，先改 specs/protocol.toml）
# ---------------------------------------------------------------------------

# 只读档申请的 7 个能力位 = specs/capabilities.toml [profiles.read-only] 的全集。
# 为什么不再只申请 ["scene.read", "engine.read"]：那条子集是 M1 当时的最小集，
# 随后的里程碑把工具面扩到了 67 个规格，只申请两个能力位会让"只读档到底能看到
# 什么"这个问题在测试里得不到回答。这里改成申请真实只读档全集，断言仍按
# "冻结的只读工具必须都在、允许更多"写，不会因为工具面变大而反复失效。
READONLY_CAPS = [
    "scene.read",
    "engine.read",
    "resource.read",
    "fs.read",
    "render.read",
    "script.read",
    "editor.ui.read",
]

HELLO_PARAMS = {
    "protocol_version": PROTOCOL_VERSION,
    "client_name": "dsh-m1-tests",
    "client_version": "0.1.0",
    "requested_capabilities": READONLY_CAPS,
    "token": "dev",
}

# 只读双能力位下可见的、恰好 4 个工具：前三个要 scene.read，最后一个要 engine.read。
# （lead 于 M1 验收时裁决：scene.node.find 已落地并有 specs/tools/scene.toml 规范，
#   所以"可见工具数"以实际 4 个为准，不为了凑 3 去改实现。）
FROZEN_TOOLS = {
    "scene.tree.get": "scene.read",
    "scene.node.get": "scene.read",
    "scene.node.find": "scene.read",
    "engine.classdb.describe": "engine.read",
}

TIER_VALUES = {"T1", "T2", "T3"}

# 冻结契约里 params 元素**必含**的字段。default/min/max/values/clamp 是可选的，
# 缺省时字段必须**不出现**（不能写成 "clamp": false 或 "values": null）。
PARAM_REQUIRED_KEYS = ("name", "type", "required", "description")

# tests/fixtures/main.tscn：Main → Box/Cam/Group(→ ChildA(→ Deep), ChildB)。
# depth=2 恰好是这 6 个（level 0..2），Deep 在 level 3，必须被截掉。
FIXTURE_DEPTH2_NAMES = ["Main", "Box", "Cam", "Group", "ChildA", "ChildB"]

# engine.classdb.describe 的 detail 枚举（specs/tools/engine.toml）。
CLASSDB_DETAIL_VALUES = ["properties", "methods", "signals", "constants", "all"]


# ---------------------------------------------------------------------------
# 断言器
# ---------------------------------------------------------------------------


class Checker:
    """记 PASS/FAIL/WARN 并打印"期望 vs 实际"，失败时人不用回去读测试代码。"""

    def __init__(self, title: str, quiet: bool = False):
        self.title = title
        self.quiet = quiet
        self.passed = 0
        self.warned = 0
        self.failures: list[str] = []

    def ok(self, cond, name: str, expected=None, actual=None) -> bool:
        if cond:
            self.passed += 1
            if not self.quiet:
                print(f"  PASS  {name}")
            return True
        self.failures.append(name)
        if not self.quiet:
            print(f"  FAIL  {name}")
            print(f"        期望 {expected!r}")
            print(f"        实际 {actual!r}")
        return False

    def eq(self, actual, expected, name: str) -> bool:
        return self.ok(actual == expected, name, expected, actual)

    def warn(self, name: str, detail: str = "") -> None:
        self.warned += 1
        if not self.quiet:
            print(f"  WARN  {name}" + (f"：{detail}" if detail else ""))

    def summary(self) -> int:
        print()
        print("-" * 72)
        print(f"{self.title}：通过 {self.passed}  失败 {len(self.failures)}  警告 {self.warned}")
        for name in self.failures:
            print(f"  未通过：{name}")
        print("结论：" + ("PASS" if not self.failures else "FAIL"))
        return 0 if not self.failures else 1


def _brief(value, limit: int = 240) -> str:
    """把结果压成一行，避免 FAIL 时刷屏。"""
    try:
        text = json.dumps(value, ensure_ascii=False, default=str)
    except (TypeError, ValueError):
        text = repr(value)
    return text if len(text) <= limit else text[:limit] + "…"


def _describe(ok: bool, payload) -> str:
    """try_call 的返回值压成一行：成功给结果摘要，失败给错误码。"""
    if ok:
        return f"成功 {_brief(payload)}"
    if isinstance(payload, RpcError):
        return f"[{payload.code}] {payload.message}" + (f"（hint: {payload.hint}）" if payload.hint else "")
    return repr(payload)


def _find_param(tool_entry: dict, param_name: str):
    if not isinstance(tool_entry, dict):
        return None
    for item in tool_entry.get("params") or []:
        if isinstance(item, dict) and item.get("name") == param_name:
            return item
    return None


# ---------------------------------------------------------------------------
# 契约断言（真引擎与假服务端共用）
# ---------------------------------------------------------------------------


def run_contract_suite(host: str, port: int, c: Checker) -> None:
    ws = WSClient(host, port, timeout=15.0)
    try:
        ws.connect()
        c.ok(True, "WebSocket 握手（校验 Sec-WebSocket-Accept）")
    except (WSError, OSError) as e:
        c.ok(False, "WebSocket 握手（校验 Sec-WebSocket-Accept）",
             "HTTP 101 + 正确的 Sec-WebSocket-Accept", f"{type(e).__name__}: {e}")
        return

    rpc = JsonRpcClient(ws, default_timeout_ms=30000)
    try:
        _check_pre_handshake(c, host, port)
        if not _check_hello(c, rpc):
            return
        tools_by_name = _check_tools_list(c, rpc)
        _check_param_optional_fields(c, tools_by_name)
        _check_scene_tree(c, rpc)
        _check_error_paths(c, rpc)
        _check_numeric_id(c, rpc)
        _check_bye(c, rpc)
    except (WSError, TimeoutError, OSError, ConnectionClosed) as e:
        c.ok(False, "套件异常中止（连接层）", "无异常", f"{type(e).__name__}: {e}")
    finally:
        ws.close()


def _check_pre_handshake(c: Checker, host: str, port: int) -> None:
    """specs/protocol.toml [connection]：unauthenticated_methods 只有 agent.hello，
    违规 → pre_handshake_error=-32003，且 pre_handshake_policy=reply_then_close。"""
    ws = WSClient(host, port, timeout=10.0)
    try:
        ws.connect()
    except (WSError, OSError) as e:
        c.ok(False, "未握手连接：能连上", "连接成功", f"{type(e).__name__}: {e}")
        return
    rpc = JsonRpcClient(ws, default_timeout_ms=8000)
    try:
        ok, payload = rpc.try_call("tools.list", {"detail": "names"}, timeout_ms=8000)
        c.ok(not ok and isinstance(payload, RpcError) and payload.code == -32003,
             "未握手就调 tools.list → -32003", "-32003", _describe(ok, payload))
        closed, why = rpc.expect_closed(3.0)
        c.ok(closed, "违规调用后服务端断开（reply_then_close）", "对端主动断开", why)
    finally:
        ws.close()


def _check_hello(c: Checker, rpc: JsonRpcClient) -> bool:
    ok, payload = rpc.try_call("agent.hello", HELLO_PARAMS, timeout_ms=20000)
    if not c.ok(ok, "agent.hello 成功", "result（不是 error）", _describe(ok, payload)):
        return False

    hello = payload if isinstance(payload, dict) else {}
    session_id = hello.get("session_id")
    c.ok(isinstance(session_id, str) and session_id != "",
         "hello.session_id 是非空字符串", "s_xxxxxxxx", session_id)

    engine = hello.get("engine")
    c.ok(isinstance(engine, dict), "hello.engine 是对象", "对象", engine)
    # 契约（lead 裁决）：engine 是 Engine::get_version_info() 的**原样透传**，
    # 版本串在 `string`（形如 "4.8-beta (custom_build)"）；**没有** `version` 别名。
    # 加别名等于制造第二个"版本号真相源"，所以这里断言 `string`，不断言 `version`。
    version = engine.get("string") if isinstance(engine, dict) else None
    c.ok(isinstance(version, str) and version != "",
         "hello.engine.string 是非空版本串", '如 "4.8-beta (custom_build)"', engine)

    c.eq(hello.get("mode"), "editor", 'hello.mode == "editor"')

    caps = hello.get("capabilities")
    c.ok(isinstance(caps, list) and all(isinstance(x, str) for x in caps),
         "hello.capabilities 是字符串数组", READONLY_CAPS, caps)
    granted = caps if isinstance(caps, list) else []
    missing = [cap for cap in READONLY_CAPS if cap not in granted]
    c.ok(not missing, "hello.capabilities 含 scene.read 与 engine.read",
         READONLY_CAPS, f"缺 {missing}；实际 {granted}")

    hello_tool_count = hello.get("tool_count")
    c.ok(isinstance(hello_tool_count, int) and hello_tool_count >= len(FROZEN_TOOLS),
         f"hello.tool_count >= {len(FROZEN_TOOLS)}（M1 冻结的只读工具都在；能力位扩张后只会更多）",
         f">= {len(FROZEN_TOOLS)}", hello_tool_count)

    etag = hello.get("tools_etag")
    c.ok(isinstance(etag, str) and etag != "",
         "hello.tools_etag 是非空字符串", "非空字符串", etag)

    limits = hello.get("limits")
    c.ok(isinstance(limits, dict), "hello.limits 是对象", "对象", limits)
    if isinstance(limits, dict):
        lacking = [k for k in ("max_batch_size", "max_frame_bytes", "max_request_timeout_ms")
                   if k not in limits]
        c.ok(not lacking,
             "hello.limits 含 max_batch_size/max_frame_bytes/max_request_timeout_ms",
             "三个键都在", f"缺 {lacking}；实际 {sorted(limits)}")
    return True


def _check_tools_list(c: Checker, rpc: JsonRpcClient) -> dict:
    """三种 detail + etag 短路。返回 name -> 工具对象（给后面的可选字段断言用）。"""
    ok, default_res = rpc.try_call("tools.list", {})
    if not c.ok(ok, "tools.list（不传 params）成功", "result", _describe(ok, default_res)):
        return {}
    default_res = default_res if isinstance(default_res, dict) else {}

    tools = default_res.get("tools")
    # 数量不写死：能力位与工具面都会随里程碑增长（M1 时 4 个，M2 加资源/引擎工具，
    # M3 加编辑器与写工具，M4 加 editor_ui）。这里只断言"至少含冻结的只读工具"，
    # 以及下面 count == len(tools) 的自洽性；"具体有哪些"由 FROZEN_TOOLS 子集断言管。
    c.ok(isinstance(tools, list) and len(tools) >= len(FROZEN_TOOLS),
         f"tools.list 默认档：tools 是数组且至少 {len(FROZEN_TOOLS)} 项",
         f">= {len(FROZEN_TOOLS)} 项数组", _brief(tools))
    tools = tools if isinstance(tools, list) else []
    c.eq(default_res.get("count"), len(tools),
         "tools.list 默认档：count == len(tools)")

    entries: dict[str, dict] = {}
    object_shaped = True
    for item in tools:
        if not isinstance(item, dict):
            object_shaped = False
            c.ok(False, "tools.list 默认档：每一项都是对象（默认 detail=params，不是 names）",
                 "对象数组", f"遇到 {type(item).__name__}: {_brief(item)}")
            continue
        name = item.get("name")
        entries[name] = item

        lacking = [k for k in ("name", "summary", "capability", "tier") if k not in item]
        c.ok(not lacking, f"工具 {name}：含 name/summary/capability/tier",
             "四个字段都在", f"缺 {lacking}")
        c.ok(item.get("tier") in TIER_VALUES, f"工具 {name}：tier ∈ {{T1,T2,T3}}",
             "T1/T2/T3", item.get("tier"))
        want_cap = FROZEN_TOOLS.get(name)
        if want_cap:
            c.eq(item.get("capability"), want_cap, f"工具 {name}：capability == {want_cap}")
        for key in ("undo", "dry_run", "async"):
            c.ok(isinstance(item.get(key), bool), f"工具 {name}：{key} 是布尔",
                 "true/false", item.get(key))

        params = item.get("params")
        c.ok(isinstance(params, list),
             f"工具 {name}：params 是数组（零参数工具允许空数组）", "数组", _brief(params))
        for p in params if isinstance(params, list) else []:
            if not isinstance(p, dict):
                c.ok(False, f"工具 {name}：params 元素都是对象", "对象", _brief(p))
                continue
            lack = [k for k in PARAM_REQUIRED_KEYS if k not in p]
            c.ok(not lack,
                 f"工具 {name}.params[{p.get('name')}]：含 name/type/required/description",
                 "四个字段都在", f"缺 {lack}；实际 {sorted(p)}")

    if object_shaped:
        missing = [t for t in FROZEN_TOOLS if t not in entries]
        c.ok(not missing,
             "tools.list 默认档：M1 冻结的只读工具都在（允许更多——能力位扩张后工具集必然变大）",
             f"含 {len(FROZEN_TOOLS)} 个", f"缺 {missing}")

    # detail="params" 显式传：与默认档同形
    p_tools: list = []
    ok, params_res = rpc.try_call("tools.list", {"detail": "params"})
    if c.ok(ok, 'tools.list detail="params" 成功', "result", _describe(ok, params_res)):
        params_res = params_res if isinstance(params_res, dict) else {}
        p_tools = params_res.get("tools")
        c.ok(isinstance(p_tools, list) and all(isinstance(x, dict) for x in p_tools),
             'detail="params"：tools 是对象数组', "对象数组", _brief(p_tools))
        c.eq(params_res.get("count"), len(p_tools) if isinstance(p_tools, list) else None,
             'detail="params"：count == len(tools)')

    # detail="names"：字符串数组（上一轮测试就是在这里用对象断言，必挂）
    ok, names_res = rpc.try_call("tools.list", {"detail": "names"})
    names = []
    if c.ok(ok, 'tools.list detail="names" 成功', "result", _describe(ok, names_res)):
        names_res = names_res if isinstance(names_res, dict) else {}
        names = names_res.get("tools")
        c.ok(isinstance(names, list) and all(isinstance(x, str) for x in names),
             'detail="names"：tools 是字符串数组', "字符串数组", _brief(names))
        names = names if isinstance(names, list) else []
        missing = [t for t in FROZEN_TOOLS if t not in names]
        c.ok(not missing, 'detail="names"：M1 冻结的只读工具都在',
             f"含 {len(FROZEN_TOOLS)} 个", f"缺 {missing}")
        # 只读档也必须能看到 editor_ui 的 T1 工具：editor.ui.read 已在
        # specs/capabilities.toml [profiles.read-only] 里授予（7 个能力位之一）。
        # 这条是新增覆盖，不是放宽——它验证"读界面"能力确实随只读档下发。
        ui_names = [n for n in names if n.startswith("editor_ui.")]
        c.ok(len(ui_names) > 0,
             'detail="names"：只读档能看到 editor_ui.* 的 T1 工具（editor.ui.read 已授予）',
             "至少 1 个 editor_ui.*", f"实际 {len(ui_names)} 个：{ui_names[:4]}")
        c.eq(names_res.get("count"), len(names), 'detail="names"：count == len(tools)')

    # detail="schema"：按 lead 裁决与 params 同形（**不**多加一个 schema 字段）。
    # 这一档存在的意义是"懒加载：先给签名，真要 schema 再单独 tools.schema"，
    # 所以它不能偷偷把整份 JSON Schema 塞进来。
    ok, schema_res = rpc.try_call("tools.list", {"detail": "schema"})
    if c.ok(ok, 'tools.list detail="schema" 成功', "result", _describe(ok, schema_res)):
        schema_res = schema_res if isinstance(schema_res, dict) else {}
        s_tools = schema_res.get("tools")
        c.ok(isinstance(s_tools, list) and all(isinstance(x, dict) for x in s_tools),
             'detail="schema"：tools 是对象数组', "对象数组", _brief(s_tools))
        s_tools = s_tools if isinstance(s_tools, list) else []
        c.eq(schema_res.get("count"), len(s_tools), 'detail="schema"：count == len(tools)')
        caps = [t for t in s_tools if isinstance(t, dict) and "schema" in t]
        c.ok(not caps, 'detail="schema"：对象里不夹带 schema 字段（与 params 同形）',
             "没有 schema 键", f"{len(caps)} 个对象带 schema 键")
        if isinstance(p_tools, list) and s_tools:
            p_keys = sorted(p_tools[0]) if isinstance(p_tools[0], dict) else []
            s_keys = sorted(s_tools[0]) if isinstance(s_tools[0], dict) else []
            c.eq(s_keys, p_keys, 'detail="schema" 与 detail="params" 的字段集合相同')

    # etag 短路：带上次 etag 再请求 → {"unchanged": true}，且不带 tools/count
    etag = default_res.get("etag")
    if c.ok(isinstance(etag, str) and etag != "",
            "tools.list 返回 etag（否则短路无从谈起）", "非空字符串", etag):
        ok, again = rpc.try_call("tools.list", {"detail": "params", "etag": etag})
        if c.ok(ok, "tools.list 带上次 etag 再请求成功", "result", _describe(ok, again)):
            again = again if isinstance(again, dict) else {}
            c.eq(again.get("unchanged"), True, '带相同 etag → {"unchanged": true}')
            c.ok("tools" not in again and "count" not in again,
                 "etag 短路回包不含 tools/count", "只有 unchanged（+etag）", sorted(again))

    return entries


def _check_param_optional_fields(c: Checker, entries: dict) -> None:
    """契约补丁：params 元素可选带 `values`（枚举）与 `clamp`（夹取例外）。

    可选字段的规矩：**缺省就不出现**——不允许 `"clamp": false` / `"values": null`。
    """
    desc = entries.get("engine.classdb.describe")
    detail_item = _find_param(desc, "detail")
    if c.ok(detail_item is not None,
            'engine.classdb.describe 有 params.detail（枚举参数）', "存在", "缺失"):
        c.eq(detail_item.get("values"), CLASSDB_DETAIL_VALUES,
             "engine.classdb.describe.params.detail.values == 5 个枚举值")

    tree = entries.get("scene.tree.get")
    limit_item = _find_param(tree, "limit")
    if c.ok(limit_item is not None, "scene.tree.get 有 params.limit", "存在", "缺失"):
        c.eq(limit_item.get("clamp"), True,
             "scene.tree.get.params.limit.clamp == true（limit 是唯一夹取例外）")

    depth_item = _find_param(tree, "depth")
    if c.ok(depth_item is not None, "scene.tree.get 有 params.depth", "存在", "缺失"):
        c.ok("clamp" not in depth_item,
             "scene.tree.get.params.depth 没有 clamp（越界必须报 -32602）",
             "不含 clamp 键", sorted(depth_item))

    for name, entry in entries.items():
        for p in entry.get("params") or []:
            if not isinstance(p, dict):
                continue
            label = f"{name}.params[{p.get('name')}]"
            if "clamp" in p:
                c.eq(p["clamp"], True, f"{label}.clamp 出现时必须是 true（不写 false）")
            if "values" in p:
                values = p["values"]
                c.ok(isinstance(values, list) and all(isinstance(v, str) for v in values),
                     f"{label}.values 出现时必须是字符串数组", "字符串数组", _brief(values))


def _node_names(nodes: list) -> list[str]:
    names = []
    for node in nodes:
        if not isinstance(node, dict):
            names.append(repr(node))
            continue
        name = node.get("name")
        if not isinstance(name, str):
            path = node.get("path")
            name = path.rstrip("/").rsplit("/", 1)[-1] if isinstance(path, str) else repr(node)
        names.append(name)
    return names


def _call_envelope(c: Checker, res, label: str) -> dict:
    """拆 tools.call 的外壳。

    `specs/protocol.toml` 的 tools.call result = ["ok", "result", "undo_seq", "ms", "dry_run"]：
    真正的工具输出在 `result.result` 里。少了这层拆包，断言会一直读到 None，
    看起来像"引擎没返回 nodes"，实际是我自己读错了层级。
    """
    if not c.ok(isinstance(res, dict), f"{label}：回包是对象", "对象", _brief(res)):
        return {}
    c.eq(res.get("ok"), True, f"{label}：顶层 ok == true")
    ms = res.get("ms")
    c.ok(isinstance(ms, (int, float)) and not isinstance(ms, bool),
         f"{label}：顶层 ms 是数字（耗时毫秒）", "数字", ms)
    body = res.get("result")
    if not c.ok(isinstance(body, dict), f"{label}：result.result 是对象",
                "对象", _brief(body)):
        return {}
    return body


def _check_scene_tree(c: Checker, rpc: JsonRpcClient) -> None:
    ok, res = rpc.try_call("tools.call", {"name": "scene.tree.get", "args": {"depth": 2}})
    if not c.ok(ok, "tools.call scene.tree.get depth=2 成功", "result", _describe(ok, res)):
        return
    res = _call_envelope(c, res, "scene.tree.get depth=2")

    nodes = res.get("nodes")
    if not c.ok(isinstance(nodes, list) and len(nodes) > 0,
                "depth=2：nodes 是非空数组", "非空数组", _brief(nodes)):
        nodes = []
    if isinstance(nodes, list) and nodes:
        c.eq(sorted(_node_names(nodes)), sorted(FIXTURE_DEPTH2_NAMES),
             "depth=2：节点名与 tests/fixtures/main.tscn 一致（6 个，不含 Deep）")
        c.eq(len(nodes), 6, "depth=2：恰好 6 个节点（depth 截断生效）")

    c.ok("truncated" in res and isinstance(res.get("truncated"), bool),
         "结果含布尔字段 truncated", "true/false", res.get("truncated"))
    c.eq(res.get("truncated"), False, "depth=2 且未超 limit：truncated == false")

    root_path = res.get("root_path")
    c.ok(isinstance(root_path, str) and root_path != "",
         "结果含非空 root_path", '如 "/root/Main"', root_path)

    total = res.get("total_matched")
    c.ok(isinstance(total, int) and not isinstance(total, bool) and total >= len(nodes),
         "total_matched >= len(nodes)", f">= {len(nodes)}", total)
    c.eq(total, 6, "depth=2：total_matched == 6")

    # limit 截断：limit=2 → 只回 2 个、truncated=true、total_matched 仍是完整匹配数
    ok, trunc = rpc.try_call("tools.call",
                             {"name": "scene.tree.get", "args": {"depth": 2, "limit": 2}})
    if c.ok(ok, "scene.tree.get depth=2 limit=2 成功", "result", _describe(ok, trunc)):
        trunc = _call_envelope(c, trunc, "scene.tree.get limit=2")
        got_nodes = trunc.get("nodes") if isinstance(trunc.get("nodes"), list) else []
        c.eq(len(got_nodes), 2, "limit=2：只回 2 个节点")
        c.eq(trunc.get("truncated"), True, "limit=2：truncated == true")
        c.eq(trunc.get("total_matched"), 6, "limit=2：total_matched 仍为 6（截断不改匹配总数）")

    # limit 超上限：唯一不报错、而是夹取的参数（夹取本身也算 truncated）
    ok, clamped = rpc.try_call("tools.call",
                               {"name": "scene.tree.get", "args": {"depth": 2, "limit": 999999}})
    if c.ok(ok, "limit=999999 不报错（limit 是唯一的夹取例外）",
            "成功返回", _describe(ok, clamped)):
        clamped = _call_envelope(c, clamped, "scene.tree.get limit=999999")
        c.eq(clamped.get("truncated"), True,
             "limit 被夹取 → truncated == true（夹取相对请求意图就是截断）")


def _check_error_paths(c: Checker, rpc: JsonRpcClient) -> None:
    # tools.call 的 name 是**工具名**，不是 RPC 方法名：工具名猜错或能力位不足 →
    # -32005 tool_not_visible（specs/protocol.toml:104）。故意不区分"不存在"与
    # "不可见"，免得把工具清单泄露给没能力的会话。
    ok, payload = rpc.try_call("tools.call", {"name": "no.such.tool", "args": {}})
    c.ok(not ok and isinstance(payload, RpcError) and payload.code == -32005,
         "tools.call 不存在的工具 → -32005 tool_not_visible", "-32005", _describe(ok, payload))

    # 对照：真正的"JSON-RPC 方法不存在"才是 -32601（specs/protocol.toml:54）。
    # 这一条和上一条是**成对**的：两个错误码不能混用。
    ok, payload = rpc.try_call("no.such.method", {})
    c.ok(not ok and isinstance(payload, RpcError) and payload.code == -32601,
         "未知 RPC 方法 → -32601 method_not_found", "-32601", _describe(ok, payload))

    ok, payload = rpc.try_call("tools.call",
                               {"name": "scene.tree.get", "args": {"depth": 9}})
    if c.ok(not ok and isinstance(payload, RpcError) and payload.code == -32602,
            "scene.tree.get depth=9（上限 8）→ -32602，不夹取",
            "-32602", _describe(ok, payload)):
        data = payload.data if isinstance(payload.data, dict) else {}
        c.ok(data.get("param") in (None, "depth"),
             "depth 越界的 error.data.param 指向 depth（若给出 data）",
             "depth 或缺失", data)

    ok, payload = rpc.try_call("tools.call",
                               {"name": "scene.tree.get", "args": {"depth": -1}})
    c.ok(not ok and isinstance(payload, RpcError) and payload.code == -32602,
         "scene.tree.get depth=-1 → -32602", "-32602", _describe(ok, payload))

    ok, payload = rpc.try_call("tools.list", {"detail": "no-such-detail"})
    c.ok(not ok and isinstance(payload, RpcError) and payload.code == -32602,
         'tools.list detail 取值非法 → -32602', "-32602", _describe(ok, payload))


def _check_numeric_id(c: Checker, rpc: JsonRpcClient) -> None:
    """数字归一化回归：引擎会把"恰好是整数"的浮点归一化成 INT。

    请求带 "id": 42，响应 id 必须等于 42 —— 不是 42.0，序列化回 JSON 应是 42。
    只看原始文本才能区分 42 与 42.0（json.loads 之后 42 == 42.0 为真）。
    """
    ok, payload = rpc.try_call("tools.list", {"detail": "names"}, request_id=42)
    if not c.ok(ok, "数字回归：请求 id=42 拿到响应", "result", _describe(ok, payload)):
        return

    raw = rpc.response_raw(42)
    parsed = {}
    if raw:
        try:
            parsed = json.loads(raw)
        except json.JSONDecodeError:
            parsed = {}
    got = parsed.get("id") if isinstance(parsed, dict) else None
    c.ok(type(got) is int and got == 42,
         '数字回归：响应 id == 42（INT，不是 42.0 或 "42"）',
         "42 (int)", f"{got!r} ({type(got).__name__})")
    c.ok(raw is not None and re.search(r'"id"\s*:\s*42(?![\d.])', raw) is not None,
         "数字回归：JSON 原文里 id 序列化为 42",
         '"id":42', (raw or "")[:160])


def _check_bye(c: Checker, rpc: JsonRpcClient) -> None:
    ok, payload = rpc.try_call("agent.bye", {"reason": "m1 测试结束"}, timeout_ms=8000)
    if c.ok(ok, "agent.bye 成功", "result", _describe(ok, payload)):
        payload = payload if isinstance(payload, dict) else {}
        c.eq(payload.get("closed"), True, "agent.bye 返回 closed == true")


# ---------------------------------------------------------------------------
# --self-test：客户端自证 + 契约套件（假服务端）+ 负向对照
# ---------------------------------------------------------------------------


def _check_client_layer(c: Checker) -> None:
    """客户端自己的能力：分片拼接、批量配对、错误映射。与引擎无关，先自证。"""
    with FakeServer(fragment_replies=True) as srv:
        ws = WSClient("127.0.0.1", srv.port, timeout=10.0)
        try:
            ws.connect()
        except (WSError, OSError) as e:
            c.ok(False, "客户端层：连假服务端", "连接成功", f"{type(e).__name__}: {e}")
            return
        rpc = JsonRpcClient(ws, default_timeout_ms=10000)
        try:
            rpc.call("agent.hello", HELLO_PARAMS)

            ok, res = rpc.try_call("tools.list", {"detail": "names"})
            c.ok(ok and isinstance(res, dict) and isinstance(res.get("tools"), list),
                 "客户端：自动拼接分片响应（text + continuation 两帧）",
                 "能解析出 tools 数组", _describe(ok, res))

            results = rpc.batch([("tools.list", {"detail": "names"}),
                                 ("tools.list", {"detail": "params"})])
            c.ok(len(results) == 2
                 and isinstance(results[0].get("tools"), list)
                 and isinstance(results[1].get("tools"), list),
                 "客户端：批量请求（JSON-RPC batch）按输入顺序配对",
                 "2 条结果、顺序与请求一致", _brief(results))

            ok, err = rpc.try_call("agent.no.such.method", {})
            c.ok(not ok and isinstance(err, RpcError) and err.code == -32601,
                 "客户端：错误响应映射成 RpcError（-32601）", "-32601", _describe(ok, err))

            rpc.notify("agent.bye", {"reason": "client layer done"})
            c.ok(True, "客户端：通知（无 id）能发出")
        finally:
            ws.close()
        if srv.error is not None:
            c.ok(False, "客户端层：假服务端无内部异常", "无异常", repr(srv.error))


# 负向对照：每个缺陷单独开一台假服务端，断言"某条具体断言确实变红"。
# 必须一次只开一个缺陷——缺陷叠在一起会互相遮盖（比如"默认档回 names"一旦打开，
# 逐项字段断言根本不会被执行，于是它红不红都说明不了问题）。
NEGATIVE_CONTROL_CASES = {
    "default_names": ("每一项都是对象", "默认 detail 被换成 names（对象数组断言应失败）"),
    "no_tier": ("含 name/summary/capability/tier", "故意漏掉 tier 字段"),
    "engine_no_string": ("hello.engine.string", "engine 对象里没有 string（版本串）"),
    "id_float": ("数字回归：响应 id == 42", "把 id 回成 42.0（浮点）"),
    "accept_depth_9": ("scene.tree.get depth=9", "depth=9 静默夹取而不是 -32602"),
    "unknown_as_32601": ("不存在的工具 → -32005", "未知工具回 -32601 而不是 -32005"),
}


def _run_negative_control(c: Checker) -> None:
    for defect, (needle, why) in NEGATIVE_CONTROL_CASES.items():
        bad = FakeServer(defects={defect}).start()
        neg = Checker(f"负向对照[{defect}]", quiet=True)
        try:
            run_contract_suite("127.0.0.1", bad.port, neg)
        finally:
            bad.stop()
        failed = "\n".join(neg.failures)
        c.ok(needle in failed,
             f"负向对照[{defect}]：`{needle}` 断言确实会红", f"该断言失败（{why}）",
             "该断言仍然 PASS —— 说明它证明不了任何东西")


def run_self_test() -> int:
    print("=" * 72)
    print("M1 契约 self-test（假服务端，不依赖引擎）")
    print("=" * 72)
    c = Checker("self-test")

    _check_client_layer(c)

    with FakeServer() as srv:
        run_contract_suite("127.0.0.1", srv.port, c)
        if srv.error is not None:
            c.ok(False, "契约套件：假服务端无内部异常", "无异常", repr(srv.error))

    _run_negative_control(c)
    return c.summary()


def run_against_engine(host: str, port: int) -> int:
    print("=" * 72)
    print(f"M1 契约验收（真引擎 {host}:{port}）")
    print("=" * 72)
    c = Checker("真引擎")
    run_contract_suite(host, port, c)
    return c.summary()


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(
        description="M1 契约验收（默认连真引擎；--self-test 用假服务端跑同一套断言）")
    ap.add_argument("--self-test", action="store_true",
                    help="不依赖引擎：假服务端 + 负向对照")
    ap.add_argument("--host", default="127.0.0.1", help="引擎地址（默认 127.0.0.1）")
    ap.add_argument("--port", type=int, default=4141, help="引擎 agent 端口（默认 4141）")
    args = ap.parse_args(argv)

    if args.self_test:
        return run_self_test()
    return run_against_engine(args.host, args.port)


if __name__ == "__main__":
    sys.exit(main())