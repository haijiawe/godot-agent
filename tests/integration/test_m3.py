#!/usr/bin/env python3
"""test_m3.py —— 写操作 + 撤销的端到端契约测试（M3）。

断言依据（契约，不是实现）：
  docs/06-tool-surface.md   §3.3.1 逻辑路径 / §3.3.2 属性值编码 / §3.3.3 dry_run 计划形状
  specs/tools/scene.toml    12 个 scene 工具的参数、返回、错误码
  specs/tools/editor_ui.toml 等
  specs/protocol.toml       tools.call 信封 [ok, result, undo_seq, ms, dry_run] 与错误码

两种跑法：
  --self-test   假服务端（m3_helpers.M3Handler），秒级，不依赖引擎
  --host/--port 真引擎（由 run_engine.py 起进程并带 --agent-write）
"""

import argparse
import sys

# Windows 控制台默认代码页 936(GBK)，打印 ⊇ / «» / µ 这类字符会抛
# UnicodeEncodeError 并让脚本以 1 退出——看起来像"测试失败"，其实是编码问题。
# 强制把标准输出/错误切到 UTF-8：测试结果不该取决于控制台设置。
for _stream in (sys.stdout, sys.stderr):
    try:
        _stream.reconfigure(encoding="utf-8")
    except (AttributeError, OSError):
        pass

import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from m3_helpers import (  # noqa: E402  必须在 sys.path 之后导入
    AGENT_ACTION_PREFIX, EDITOR_WRITE_CAPS, E_CONFLICT, E_INVALID_PARAMS,
    E_NOT_FOUND, E_PRECONDITION, E_STALE_HANDLE, E_TOOL_NOT_VISIBLE,
    M3Handler, PROTOCOL_VERSION, READ_ONLY_CAPS, TEST_PREFIX, TIER_VALUES,
    UNDOABLE_WRITE_TOOLS, WRITE_ONLY_TOOLS, READ_ONLY_TOOLS,
    Checker, ConnectionClosed, FakeServer, RpcError, WSClient, JsonRpcClient, WSError,
    _bad_paths, _brief, _describe, _find_by_name, _names, _paths, _walk,
    call_tool, find_node, node_get, open_write_session, tree_get,
)

def _group_a_visibility(c: Checker, host, port, rpc_w, rpc_r, hello_w):
    """A：写档的可见性（能力位 → tools.list 是 agent 推断能力边界的唯一来源）。"""
    caps = (hello_w or {}).get("capabilities") or []
    c.ok("scene.write" in caps, "A1 写档 hello 授予 scene.write", "含 scene.write", caps,
         "specs/capabilities.toml [profiles.editor]")
    c.ok("editor.undo" in caps, "A2 写档 hello 授予 editor.undo", "含 editor.undo", caps,
         "specs/capabilities.toml [profiles.editor]")
    # 不写死能力位个数：个数随里程碑涨（editor.ui.* 就是后加的）。
    # 真契约是"所请 == 实得"——请求全集里每一个都必须在 hello 里被授予，
    # 少一个就说明发生了静默裁剪（specs/capabilities.toml 明令禁止部分授予）。
    c.ok(set(EDITOR_WRITE_CAPS) <= set(caps),
         "A3 写档 hello 授予所请的全部能力位（不静默裁剪）",
         f"{len(EDITOR_WRITE_CAPS)} 个全授予",
         sorted(set(EDITOR_WRITE_CAPS) - set(caps)),
         "specs/capabilities.toml：请求超上限要整体失败，不部分授予")

    ok, listing = rpc_w.try_call("tools.list", {"detail": "params"})
    entries = (listing or {}).get("tools") or []
    names = [e.get("name") for e in entries if isinstance(e, dict)]
    c.eq(len(entries), (listing or {}).get("count"),
         "A4 tools.list 的 count == tools 数组长度", "specs/protocol.toml tools.list")
    # 不写死工具总数：工具面会随里程碑增长（editor_ui 的 25 个已接入 20 个）。
    # 真正该守的是"这些已知工具一个都不能少"，以及"允许更多、但不许更少"。
    known = set(READ_ONLY_TOOLS) | set(WRITE_ONLY_TOOLS)
    c.ok(known <= set(names),
         f"A5 写档可见工具 ⊇ 已知的 {len(known)} 个（只读 {len(READ_ONLY_TOOLS)} + 写 {len(WRITE_ONLY_TOOLS)}）",
         "已知工具全在（允许额外工具）", sorted(known - set(names)),
         "specs/tools/*.toml + 真机实测差集")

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
    # 同样不写死数字（editor.ui.read 让只读档能力位从 6 变 7，可见工具也会涨）。
    # 契约只有两条：只读档明显更少、且 5 个写工具一个都看不见。
    c.ok(len(names_r) < len(names),
         "A11 只读会话可见工具数 < 写档（能力位过滤生效）",
         f"< {len(names)}", len(names_r),
         "specs/capabilities.toml [profiles.read-only]")
    c.ok(set(READ_ONLY_TOOLS) <= set(names_r),
         "A11b 10 个只读工具在只读档全可见", "全部可见",
         sorted(set(READ_ONLY_TOOLS) - set(names_r)),
         "specs/tools/*.toml 的 capability = *.read 类")
    c.ok(not (set(WRITE_ONLY_TOOLS) & set(names_r)),
         "A12 只读会话看不见任何写工具", "10 个写工具都不在", 
         sorted(set(WRITE_ONLY_TOOLS) & set(names_r)),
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
        c.eq((dry or {}).get("dry_run"), True, "C2 dry_run 信封标记",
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

    # 全局约定第 4 条：句柄有两种失败，别混为一谈。
    # 999999 从来没发给过本会话 → not_found（"你在编句柄，回头重取"）。
    ok_sh, err_sh = call_tool(rpc_w, "scene.node.set", {"handle": 999999,
                                                       "properties": {"position": [0, 0, 0]}})
    c.ok(not ok_sh and isinstance(err_sh, RpcError) and err_sh.code == E_NOT_FOUND,
         "D13 set 用从未发过的句柄 → -32007 not_found", E_NOT_FOUND,
         _describe(ok_sh, err_sh),
         "specs/tools/scene.toml 全局约定第 4 条：没发过 = not_found")

    # 配对断言：句柄**发过**、但对象已经不在树上 → stale_handle（"世界变了，重读场景"）。
    ok_c, created = call_tool(rpc_w, "scene.node.create",
                              {"type": "Node3D", "name": f"{TEST_PREFIX}Stale"})
    stale_handle = (((created or {}).get("result") or {}).get("handles") or [None])[0]
    if not c.ok(ok_c and stale_handle is not None,
                "D14a 前置：造一个节点拿到真实句柄", "handles[0] 是整数",
                _describe(ok_c, created), "specs/tools/scene.toml scene.node.create"):
        return
    ok_d, deleted = call_tool(rpc_w, "scene.node.delete", {"handle": stale_handle})
    if not c.ok(ok_d, "D14b 前置：把该节点删掉（句柄从此失效）", "ok=true",
                _describe(ok_d, deleted), "specs/tools/scene.toml scene.node.delete"):
        return
    ok_s, err_s = call_tool(rpc_w, "scene.node.set",
                            {"handle": stale_handle,
                             "properties": {"position": [0, 0, 0]}})
    # 硬断言（不再是 xfail）：引擎侧已按方案 (b) 修好——resolve() 要求对象还在树上，
    # 游离节点即 STALE，且**不回收、不记墓碑**，所以撤销把节点挂回树上后同号自动恢复可用。
    c.ok(not ok_s and isinstance(err_s, RpcError) and err_s.code == E_STALE_HANDLE,
         "D14 发过但已失效的句柄 → -32006 stale_handle", E_STALE_HANDLE,
         _describe(ok_s, err_s),
         "specs/tools/scene.toml 全局约定第 4 条：发过且对象不在树上 = stale_handle")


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
    # 引擎已实现 is_connected 预检（scene_write.cpp 的 signal.connect），所以这里是
    # 硬断言：重复连接必须回 conflict，而不是靠引擎在 commit 阶段报错退化成 internal_error。
    c.ok(not ok_dup and isinstance(err, RpcError) and err.code == E_CONFLICT,
         "G4 重复连接同一信号 → -32014 conflict", E_CONFLICT, _describe(ok_dup, err),
         "specs/tools/scene.toml signal.connect errors 含 conflict")
    # 冲突原因必须是机器可读的：agent 要据此判断"是我重复了"还是"别的东西改了状态"。
    # 键名在两份材料里不一致（specs/protocol.toml 的 hint 写 data.conflict，派单说明写
    # data.reason），所以两个键都接受，但**值**必须明确。
    dup_data = (err.data or {}) if isinstance(err, RpcError) else {}
    dup_reason = dup_data.get("conflict") or dup_data.get("reason")
    c.ok(dup_reason == "already_connected",
         "G4b 冲突原因 data.conflict/reason == already_connected",
         chr(39) + "already_connected" + chr(39), dup_data,
         "specs/protocol.toml -32014 hint：data.reason 是机器可读原因")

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


def _group_h2_redo(c: Checker, rpc_w):
    """H2：editor.redo（真栈重做，不是再执行一次写操作）。"""
    ok_c, rc = call_tool(rpc_w, "scene.node.create",
                         {"type": "Node3D", "name": f"{TEST_PREFIX}Redo"})
    if not c.ok(ok_c, "H11 redo 前置：create 成功", "ok=true", _describe(ok_c, rc),
                "specs/tools/scene.toml scene.node.create"):
        return

    ok0, err0 = call_tool(rpc_w, "editor.redo", {"steps": 0})
    c.ok(not ok0 and isinstance(err0, RpcError) and err0.code == E_INVALID_PARAMS,
         "H12 editor.redo steps=0 → -32602", E_INVALID_PARAMS, _describe(ok0, err0),
         "specs/tools/scene.toml editor.redo param steps min=1")

    ok_u, ru = call_tool(rpc_w, "editor.undo", {"steps": 1, "agent_only": True})
    c.ok(ok_u, "H13 redo 前置：撤销 create 成功", "ok=true", _describe(ok_u, ru),
         "specs/tools/scene.toml editor.undo")
    ok_t, tree_gone = tree_get(rpc_w)
    c.ok(ok_t and _find_by_name((tree_gone or {}).get("nodes"), f"{TEST_PREFIX}Redo") is None,
         "H14 撤销后节点消失", "不在了", _names((tree_gone or {}).get("nodes"))[:8],
         "docs/07：撤销回滚状态")

    ok_r, rr = call_tool(rpc_w, "editor.redo", {"steps": 1, "agent_only": True})
    body = (rr or {}).get("result") or {}
    c.ok(ok_r and body.get("redone") == 1, "H15 editor.redo 重做 1 个动作",
         1, _describe(ok_r, rr), "specs/tools/scene.toml editor.redo returns")
    ok_t, tree_back = tree_get(rpc_w)
    c.ok(ok_t and _find_by_name((tree_back or {}).get("nodes"), f"{TEST_PREFIX}Redo") is not None,
         "H16 重做后节点真的回来了", "能查到", _names((tree_back or {}).get("nodes"))[:8],
         "docs/07：redo 必须真的重放，不是只加计数")

    ok_r2, rr2 = call_tool(rpc_w, "editor.redo", {"steps": 1, "agent_only": True})
    c.ok(ok_r2 and ((rr2 or {}).get("result") or {}).get("redone") == 0,
         "H17 没有可重做时 redone == 0（不报错）", 0, _describe(ok_r2, rr2),
         "editor.redo 的收尾语义与 undo 一致")

    ok_clean, rclean = call_tool(rpc_w, "editor.undo", {"steps": 1, "agent_only": True})
    c.ok(ok_clean, "H18 redo 测试收尾：再撤销一次", "ok=true", _describe(ok_clean, rclean),
         "测试必须自己收尸")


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

    # E7：dry_run 删除必须不改状态，且能对非根节点产出计划。
    # 必须在测量 before 之前造这个 scratch 节点：否则后面 undo(1) 撤的是它，不是删除。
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

    ok_t, tree0 = tree_get(rpc_w)
    before = len(_walk((tree0 or {}).get("nodes")))

    ok, res = call_tool(rpc_w, "scene.node.delete", {"handle": parent})
    body = (res or {}).get("result") or {}
    if not c.ok(ok, "E2 删除含子树的节点成功", "ok=true", _describe(ok, res),
                "specs/tools/scene.toml scene.node.delete"):
        return
    removed = body.get("removed")
    c.ok(isinstance(removed, int) and not isinstance(removed, bool),
         "E3 removed 是 int（本次从树里摘掉的节点总数，含子树）",
         "int（早期实现误填成节点对象，客户端按 int 解析会崩）", removed,
         "specs/tools/scene.toml scene.node.delete returns")
    c.eq(removed, 4, "E3b removed == 4（父 1 + 子 3）",
         "specs/tools/scene.toml scene.node.delete returns")
    nodes_removed = body.get("removed_nodes")
    c.ok(isinstance(nodes_removed, list) and len(nodes_removed) == 1,
         "E4 removed_nodes 是长度 1 的数组（只摘了 Tree 这一个根）",
         "1 个元素", _brief(nodes_removed),
         "specs/tools/scene.toml scene.node.delete returns")
    first = (nodes_removed or [{}])[0] if isinstance(nodes_removed, list) else {}
    c.ok(isinstance(first, dict) and {"handle", "path", "type"} <= set(first),
         "E4b removed_nodes[0] 含 handle/path/type", "{handle,path,type}",
         sorted(first.keys()) if isinstance(first, dict) else first,
         "specs/tools/scene.toml scene.node.delete returns")
    c.ok(not _bad_paths([first.get("path")]),
         "E4c removed_nodes[0].path 是逻辑路径", "/root/Main/T3ProbeTree",
         first.get("path"), "docs/06 §3.3.1")
    c.eq(body.get("removed_subtree_nodes"), 3,
         "E4d removed_subtree_nodes == 3（其中属于子树的后代数量）",
         "specs/tools/scene.toml scene.node.delete returns")
    # 这条是"三个数自洽"，比逐个对数字更能抓漂移：
    if isinstance(removed, int) and isinstance(nodes_removed, list):
        c.eq(removed, len(nodes_removed) + (body.get("removed_subtree_nodes") or 0),
             "E4e removed == len(removed_nodes) + removed_subtree_nodes",
             "specs/tools/scene.toml scene.node.delete returns")
    seq = (res or {}).get("undo_seq")
    c.ok(isinstance(seq, int) and seq > 0, "E5 delete 的 undo_seq > 0", "int > 0", seq,
         "specs/protocol.toml tools.call")

    ok_t, tree = tree_get(rpc_w)
    after = len(_walk((tree or {}).get("nodes")))
    c.eq(after, before - 4, "E6 删除后节点数减少 4", "specs/tools/scene.toml scene.node.delete")

    # E7 已在测量 before 之前完成（见上）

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


def _group_e2_delete_confirm(c: Checker, rpc_w):
    """E2：删 >10 个节点必须走 dispatcher 确认门（-32012 + token → 带票重发 ok）。

    回归防线：修复前 scene.node.delete 自造令牌、回 -32012 却不给 confirm_request，
    被 dispatcher 判成工具实现错误（-32603），这条路径**永远走不通**。E 组只删 4 个
    节点（阈值 10 以下）抓不到它，所以这里专门造 13 个节点把门踩出来。
    """
    ok_p, rp = call_tool(rpc_w, "scene.node.create",
                         {"type": "Node3D", "name": f"{TEST_PREFIX}Big"})
    parent = (((rp or {}).get("result") or {}).get("handles") or [None])[0]
    if not c.ok(ok_p and parent is not None, "E2-1 造父节点成功", "ok=true",
                _describe(ok_p, rp), "specs/tools/scene.toml scene.node.create"):
        return
    for i in range(12):
        call_tool(rpc_w, "scene.node.create",
                  {"type": "Node", "name": f"{TEST_PREFIX}BigKid{i}", "parent": parent})

    # 不带票删 13 个节点 → 必须被确认门拦下，且给出可签字的请求。
    ok, res = call_tool(rpc_w, "scene.node.delete", {"handle": parent})
    code = getattr(res, "code", None)
    data = getattr(res, "data", None) or {}
    c.ok(not ok and code == -32012, "E2-2 删 13 节点被拦 -32012（不是 -32603）",
         "-32012 confirmation_required", code,
         "docs/07 §6：工具回 -32012 必须给 confirm_request，否则判 -32603")
    token = data.get("confirm_token") or ""
    c.ok(bool(token), "E2-3 dispatcher 签发 confirm_token", "非空", token[:12] + "...",
         "docs/07 §6：令牌由 dispatcher 签发，工具不自造")
    c.ok(bool(data.get("confirm_request")), "E2-4 给了人读的 confirm_request", "非空",
         str(data.get("confirm_request"))[:60], "docs/07 §6")
    c.eq(data.get("node_count"), 13, "E2-5 data.node_count == 13",
         "specs/tools/scene.toml scene.node.delete")

    # 带票原样重发 → 真正执行。
    ok, res = call_tool(rpc_w, "scene.node.delete", {"handle": parent}, confirm=token)
    body = (res or {}).get("result") or {}
    c.ok(ok, "E2-6 带 params.confirm 重发 → 执行成功", "ok=true", _describe(ok, res),
         "docs/07 §6：token 放 tools.call 的 params.confirm")
    c.eq(body.get("removed"), 13, "E2-6b removed == 13",
         "specs/tools/scene.toml scene.node.delete returns")

    # dry_run 不触发确认门（预演不执行，拦住反而让 agent 没法先问风险）。
    ok_p2, rp2 = call_tool(rpc_w, "scene.node.create",
                           {"type": "Node3D", "name": f"{TEST_PREFIX}Big2"})
    p2 = (((rp2 or {}).get("result") or {}).get("handles") or [None])[0]
    for i in range(12):
        call_tool(rpc_w, "scene.node.create",
                  {"type": "Node", "name": f"{TEST_PREFIX}Big2Kid{i}", "parent": p2})
    ok, res = call_tool(rpc_w, "scene.node.delete", {"handle": p2}, dry_run=True)
    c.ok(ok and (res or {}).get("dry_run"), "E2-7 dry_run 大范围删除不触发确认门",
         "ok=true dry_run", _describe(ok, res), "docs/07 §6：dry_run 不拦")
    # 收尾：真删 Big2（带票），不给 L 组留一堆节点。
    ok, res = call_tool(rpc_w, "scene.node.delete", {"handle": p2})
    t2 = (getattr(res, "data", None) or {}).get("confirm_token") or ""
    call_tool(rpc_w, "scene.node.delete", {"handle": p2}, confirm=t2)


def _group_l_cleanup(c: Checker, rpc_w, baseline_names, prior_failures=()):
    """L：收尾——把测试造的东西全部撤掉，场景回到基线。

    为什么这里要"条件守卫"而不是硬断言：L 组是**级联受害者**。前面某一步写操作
    失败（没产生 undo_seq）时，撤销栈就是空的，收尾自然撤不干净 —— 这时候红的是
    前面那一步，不是收尾逻辑。所以：

      * 前面有失败 → 收尾把"撤不干净"记成 WARN 并打印前序失败清单（定位入口）；
      * 前面全绿   → "撤不干净"是真的收尾/撤销缺陷，硬红。
    """
    leftover_before = []
    ok_t0, tree0 = tree_get(rpc_w)
    if ok_t0:
        leftover_before = [n for n in _names((tree0 or {}).get("nodes"))
                           if isinstance(n, str) and n.startswith(TEST_PREFIX)]

    undo_error = None
    for _ in range(60):
        ok, res = call_tool(rpc_w, "editor.undo", {"steps": 1, "agent_only": True})
        if not ok:
            # 「没有可撤销的动作」是收尾的正常终点，不是错误：撤干净了自然就没得撤。
            # 之前把它记成 undo_error，于是"场景已经回到基线"仍被判 dirty —— 那是
            # 测试自己的逻辑缺陷（把成功条件当成失败条件），不是引擎缺陷。
            if (isinstance(res, RpcError)
                    and (res.data or {}).get("reason") == "nothing_to_undo"):
                break
            undo_error = _describe(ok, res)
            break
        if ((res or {}).get("result") or {}).get("undone") == 0:
            break

    ok_t, tree = tree_get(rpc_w)
    leftovers = [n for n in _names((tree or {}).get("nodes"))
                 if isinstance(n, str) and n.startswith(TEST_PREFIX)]
    final = set(_names((tree or {}).get("nodes")))
    dirty = bool(leftovers) or not baseline_names.issubset(final) or undo_error is not None

    if not dirty:
        c.ok(True, "L1 收尾后没有测试残留节点（场景回到基线）", "无残留", "无残留",
             "测试必须自己收尸，否则下一次跑就不干净")
        return

    detail = {
        "undo_error": undo_error,
        "leftovers": leftovers,
        "missing_baseline": sorted(set(baseline_names) - final),
    }
    if prior_failures:
        # 级联：定位入口是前序失败，不是收尾逻辑。打印出来让人知道先修哪个。
        c.warn("L1 收尾未干净（级联，非收尾逻辑问题）",
               f"detail={_brief(detail)}；先修前面第一个失败：{prior_failures[0]}"
               f"（共 {len(prior_failures)} 条前序失败）",
               "测试顺序依赖：L 组必须在前面全绿时才有判定意义")
        return

    c.ok(False, "L1 收尾后没有测试残留节点", "无残留", _brief(detail),
         "测试必须自己收尸，否则下一次跑就不干净")


def run_contract_suite(host: str, port: int, c: Checker) -> None:
    """真引擎与假服务端共用的那一套断言。"""
    ws_w = ws_r = None
    try:
        ws_w, rpc_w, hello_w = open_write_session(host, port)
        ws_r, rpc_r, _hello_r = open_write_session(host, port, caps=READ_ONLY_CAPS)
    except (WSError, OSError, RpcError) as e:
        # RpcError 在这里出现只有一个现实原因：引擎没授予写能力位。
        # 最典型的是二进制比源码旧（--agent-write 的解析顺序修过一版），
        # 或者忘了给 run_engine.py 加 --agent-write。
        hint = ""
        if isinstance(e, RpcError) and e.code == -32003:
            hint = ("\n  → 引擎没有授予写能力位。检查两件事："
                    "\n     1) run_engine.py 是否带了 --agent-write；"
                    "\n     2) bin 里的 exe 是不是比 engine/modules/agenthost 的源码旧（需重编）。")
        c.ok(False, "握手：建立写档 + 只读档两条连接", "两条都连上",
             f"{type(e).__name__}: {e}{hint}",
             "specs/protocol.toml [connection] max_peers=4")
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
            print("\n-- H2 editor.redo --")
        try:
            _group_h2_redo(c, rpc_w)
        except Exception as e:  # noqa: BLE001
            c.ok(False, "H2 组：未抛异常", "正常返回", f"{type(e).__name__}: {e}")

        if not c.quiet:
            print("\n-- E scene.node.delete --")
        try:
            _group_e_delete(c, rpc_w)
        except Exception as e:  # noqa: BLE001
            c.ok(False, "E 组：未抛异常", "正常返回", f"{type(e).__name__}: {e}")

        # E2 只在真引擎轮次跑：确认门由**真 dispatcher** 强制（ctx.confirmed + 签发
        # token），假服务端没有这套机制（也不该有——它没有文件系统/令牌表）。在假服务端
        # 上跑 E2 只会得到"假服务端没模拟确认门"的假红，证明不了引擎的任何事。
        if c.real:
            if not c.quiet:
                print("\n-- E2 delete 确认门（>10 节点）--")
            try:
                _group_e2_delete_confirm(c, rpc_w)
            except Exception as e:  # noqa: BLE001
                c.ok(False, "E2 组：未抛异常", "正常返回", f"{type(e).__name__}: {e}")

        if not c.quiet:
            print("\n-- L 收尾复原 --")
        try:
            # 级联守卫：把此刻的前序失败清单交给 L 组，让它区分"收尾逻辑错"与"前面就错了"。
            _group_l_cleanup(c, rpc_w, baseline_names, prior_failures=list(c.failures))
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
    # 2026-11-16 新增：三条断言对应的旧行为（引擎修复前）必须能把它们打红，
    # 否则"改成新判据"这件事没人能证明是对的。
    "handle_never_issued_as_stale": (
        "D13 set 用从未发过的句柄 → -32007 not_found",
        "把没发过的句柄也回成 stale_handle（修复前的行为）"),
    "delete_removed_object": (
        "E3 removed 是 int（本次从树里摘掉的节点总数，含子树）",
        "把 removed 回成节点对象（修复前的行为）"),
    "signal_conflict_internal": (
        "G4 重复连接同一信号 → -32014 conflict",
        "把重复连接回成 internal_error（修复前的行为）"),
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
    c = Checker("真引擎", real=True)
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