#!/usr/bin/env python3
"""test_batch.py —— tools.batch（原子批量执行 + 撤销栈回滚）的契约测试。

断言依据（契约，不是实现）：
  specs/protocol.toml   tools.batch 的 params [calls, atomic] 与 result 七个键
  specs/protocol.toml   invalid_params(-32602)：calls 缺失/不在 1..32/元素形状错
  docs/06-tool-surface.md  tools.call 信封 [ok, result, undo_seq, ms, dry_run]
                        —— 批量的 results[i] 与之**同形**，所以这里用同一套键集断言
  specs/tools/scene.toml   scene.node.create / scene.node.delete 的参数与 undo=true
  specs/tools/resource.toml fs.write 的 undo=false —— 不可撤销步骤否决整次回滚

两种跑法：
  --self-test   纯静态：解析 specs/protocol.toml、比对 C++ 侧的常量与回包键。
                不开服务端、不建节点，秒级。只验"契约形状"——这正是本次新增
                方法最容易悄悄漂移的地方（方法名拼错、上限写错、漏一个回包键）。
  --host/--port 真引擎（由 run_engine.py 起进程并带 --agent-write）。真断言在
                真撤销栈上验"回滚到底有没有真的把节点退掉"。

为什么 self-test 不用假服务端：假引擎是"另一份实现"，它对了不能证明引擎对，
它错了却会把测试拖红。本次能静态查的都静态查了；剩下必须跑真引擎的部分
（撤销栈的真实行为）无法用假服务端代替，所以在 --self-test 里明确跳过而不是
用假的顶替。
"""

import argparse
import sys

# Windows 控制台默认代码页 936(GBK)，打印中文/箭头会抛 UnicodeEncodeError 并让
# 脚本以 1 退出——看起来像"测试失败"，其实是编码问题。测试结果不该取决于控制台设置。
for _stream in (sys.stdout, sys.stderr):
    try:
        _stream.reconfigure(encoding="utf-8")
    except (AttributeError, OSError):
        pass

import time
import tomllib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from m3_helpers import (  # noqa: E402  必须在 sys.path 之后导入
    E_INVALID_PARAMS,
    TEST_PREFIX,
    Checker,
    RpcError,
    _brief,
    _describe,
    _names,
    call_tool,
    open_write_session,
    tree_get,
)

# ===========================================================================
# 契约常量（从 specs 抄下来，测试与 specs 互为对照）
# ===========================================================================

BATCH_METHOD = "tools.batch"
MAX_BATCH_CALLS = 32

# 回包的七个键，一个不多一个不少。刻意用集合而非子集判断：
# "多返回一个键"也是契约漂移（客户端会开始依赖它，然后再也删不掉）。
BATCH_RESULT_KEYS = frozenset({
    "results", "applied", "rolled_back", "rolled_back_count",
    "non_undoable", "stopped_at", "partial",
})

# 单次 tools.call 成功回包的键集（dispatcher_tools_call.cpp 的成功分支）。
# results[i] 必须与它同形——这是契约里明写的"客户端可以用同一套解析代码"。
CALL_ENVELOPE_KEYS = frozenset({"ok", "result", "undo_seq", "ms", "dry_run"})

# 自造节点的名字前缀。比 TEST_PREFIX 多一段，收尾时只清自己的东西。
BATCH_PREFIX = TEST_PREFIX + "Batch"

REPO_ROOT = Path(__file__).resolve().parents[2]
PROTOCOL_TOML = REPO_ROOT / "specs" / "protocol.toml"
AGENTHOST = REPO_ROOT / "engine" / "modules" / "agenthost"
BATCH_CPP = AGENTHOST / "dispatch" / "dispatcher_batch.cpp"
DISPATCHER_CPP = AGENTHOST / "dispatch" / "dispatcher.cpp"
DISPATCHER_H = AGENTHOST / "dispatch" / "dispatcher.h"
ERRORS_GEN_H = AGENTHOST / "protocol" / "errors.gen.h"
DISPATCH_README = AGENTHOST / "dispatch" / "README.md"

# res:// 在集成测试工程里落地的真实目录（run_engine.py 用 tests/fixtures 当
# 工程根）。fs.write 探测文件写在这里，收尾时按文件名删掉。
RES_ROOT = REPO_ROOT / "tests" / "fixtures"

_seq = 0


def _uniq(tag: str) -> str:
    """造一个本次运行内唯一、且是合法节点名的名字。"""
    global _seq
    _seq += 1
    return f"{BATCH_PREFIX}{tag}{_seq}"


# ===========================================================================
# 批量调用的小工具
# ===========================================================================

def batch_call(rpc, calls, atomic=None, timeout_ms=None):
    """发一次 tools.batch。atomic=None 表示**不传**该字段（验默认值）。"""
    params = {"calls": calls}
    if atomic is not None:
        params["atomic"] = atomic
    return rpc.try_call(BATCH_METHOD, params, timeout_ms=timeout_ms)


def _create_item(name, type_name="Node3D", dry_run=None):
    item = {"name": "scene.node.create", "args": {"type": type_name, "name": name}}
    if dry_run is not None:
        item["dry_run"] = dry_run
    return item


# 从未发出过的句柄：必然 404（test_m3 D13 用同一判据）。用它当"一定失败的那条"，
# 而不是靠拼错参数名——后者会因为 schema 校验先失败，验不到"工具执行期失败"这条路径。
BOGUS_HANDLE = 2147483000


def _bad_delete_item():
    return {"name": "scene.node.delete", "args": {"handle": BOGUS_HANDLE}}


def _scene_names(rpc):
    """当前编辑场景的节点名集合；取不到时返回 None（调用方据此判红）。"""
    ok, body = tree_get(rpc)
    if not ok:
        return None
    return _names((body or {}).get("nodes"))


def _has_node(rpc, name):
    names = _scene_names(rpc)
    return names is not None and name in names


# ===========================================================================
# B1..B5：真引擎上的行为断言
# ===========================================================================

def _group_b1_all_success(c: Checker, rpc):
    """B1：两条 create 全成功 → 什么都没回滚。"""
    n1, n2 = _uniq("B1a"), _uniq("B1b")
    ok, res = batch_call(rpc, [_create_item(n1), _create_item(n2)])
    if not c.ok(ok, "B1 两条 create 的批量调用本身成功", "ok=true", _describe(ok, res),
                "specs/protocol.toml tools.batch"):
        return

    c.eq(res.get("applied"), 2, "B1.1 applied == 2（两条都执行成功）",
         "tools.batch 的 applied 定义")
    c.eq(res.get("rolled_back"), False, "B1.2 全成功时 rolled_back == false",
         "没有失败就没有回滚")
    c.eq(res.get("rolled_back_count"), 0, "B1.3 全成功时 rolled_back_count == 0")
    c.eq(res.get("non_undoable"), [], "B1.4 全成功时 non_undoable 为空")
    c.eq(res.get("stopped_at"), 2, "B1.5 全成功时 stopped_at == calls 长度",
         "契约：全部成功时 stopped_at 等于 calls 的条数")
    c.eq(res.get("partial"), False, "B1.6 全成功时 partial == false")

    results = res.get("results") or []
    c.eq(len(results), 2, "B1.7 results 长度 == 2（只含已执行的）")
    if len(results) == 2:
        c.eq(set(results[0].keys()), set(CALL_ENVELOPE_KEYS),
             "B1.8 results[0] 的键集与单次 tools.call 成功回包相同",
             "results[i] 与 tools.call 回包同形（契约）")
        c.eq(results[0].get("ok"), True, "B1.9 results[0].ok == true")
        seq = results[0].get("undo_seq")
        c.ok(isinstance(seq, int) and seq > 0,
             "B1.10 results[0].undo_seq 是正整数（可回滚的前提）",
             "int > 0", repr(seq),
             "undo_seq = 撤销栈累计 commit 数；0/null 意味着这一步不可回滚")

    c.ok(_has_node(rpc, n1) and _has_node(rpc, n2),
         "B1.11 两条 create 的节点确实在场景里（没被误回滚）",
         "两个节点都在", f"n1={_has_node(rpc, n1)} n2={_has_node(rpc, n2)}")


def _group_b2_rollback_on_failure(c: Checker, rpc):
    """B2：create 成功后下一条失败 → 已生效的 create 真的被退掉。"""
    created, keep = _uniq("B2"), _uniq("B2keep")
    ok, res = batch_call(rpc, [_create_item(created), _bad_delete_item()])
    if not c.ok(ok, "B2 批量调用本身成功（失败在 results 里，不是 RPC 错误）",
                "ok=true", _describe(ok, res),
                "契约：某条工具调用失败不是 RPC 错误"):
        return

    c.eq(res.get("applied"), 1, "B2.1 applied == 1（只有第一条成功）")
    c.eq(res.get("stopped_at"), 1, "B2.2 stopped_at == 1（失败那条的下标）",
         "fail-fast：遇到第一个失败就停")
    c.eq(res.get("rolled_back"), True, "B2.3 rolled_back == true（已生效步骤被退回）",
         "原子语义：atomic 默认 true 且失败 → 回滚")
    c.eq(res.get("rolled_back_count"), 1, "B2.4 rolled_back_count == 1（退了一步）")
    c.eq(res.get("non_undoable"), [], "B2.5 non_undoable 为空（create 声明了 undo=true）")

    results = res.get("results") or []
    c.eq(len(results), 2, "B2.6 results 含成功那条 + 失败那条（共 2 条）")
    if len(results) == 2:
        c.eq(results[0].get("ok"), True, "B2.7 results[0].ok == true")
        c.eq(results[1].get("ok"), False, "B2.8 results[1].ok == false")
        err = results[1].get("error") or {}
        c.ok(isinstance(err.get("code"), int),
             "B2.9 失败元素带 error.code（与 tools.call 失败同形）",
             "int", _brief(err), "results[i] 与 tools.call 回包同形")

    c.ok(not _has_node(rpc, created),
         "B2.10 被回滚的节点在 scene.tree.get 里查不到了",
         "查不到", "仍然存在",
         "回滚必须真的动撤销栈，而不是只把 rolled_back 置 true")

    # 顺带确认回滚没有伤及无辜：再造一个节点并留着，收尾统一撤。
    ok2, res2 = batch_call(rpc, [_create_item(keep)])
    if ok2:
        c.ok(_has_node(rpc, keep),
             "B2.11 回滚只退本批次自己的步骤（后续 create 依然生效）",
             "新节点在", "新节点不在",
             "回滚走 editor.undo 且 agent_only=true")


def _group_b3_no_atomic(c: Checker, rpc):
    """B3：atomic=false 时停在失败处，一律不回滚。"""
    created = _uniq("B3")
    ok, res = batch_call(rpc, [_create_item(created), _bad_delete_item()], atomic=False)
    if not c.ok(ok, "B3 atomic=false 的批量调用本身成功", "ok=true", _describe(ok, res)):
        return

    c.eq(res.get("applied"), 1, "B3.1 applied == 1")
    c.eq(res.get("stopped_at"), 1, "B3.2 stopped_at == 1")
    c.eq(res.get("rolled_back"), False, "B3.3 atomic=false 时 rolled_back == false",
         "调用方明确关掉了原子语义")
    c.eq(res.get("rolled_back_count"), 0, "B3.4 rolled_back_count == 0")
    c.eq(res.get("non_undoable"), [],
         "B3.5 non_undoable 为空（没回滚，就没什么可归咎）")
    c.eq(res.get("partial"), True,
         "B3.6 partial == true（批停了，但已生效的步骤还留着）",
         "partial 专门用来区分'没东西可回滚'与'回滚被否决'")
    c.ok(_has_node(rpc, created),
         "B3.7 atomic=false 时已生效的节点仍在场景里",
         "节点在", "节点不在")


def _group_b4_dry_run(c: Checker, rpc):
    """B4：dry_run 逐条透传给对应工具。"""
    name = _uniq("B4")
    ok, res = batch_call(rpc, [_create_item(name, dry_run=True), _bad_delete_item()])
    if not c.ok(ok, "B4 含 dry_run 元素的批量调用本身成功", "ok=true",
                _describe(ok, res), "dry_run 逐条透传给对应工具"):
        return

    results = res.get("results") or []
    c.eq(len(results), 2, "B4.1 results 两条（第一条成功、第二条失败）")
    if len(results) >= 1:
        c.eq(results[0].get("dry_run"), True,
             "B4.2 results[0].dry_run == true（透传生效）",
             "元素级 dry_run 必须盖住整批，但不能丢")
        c.eq(results[0].get("undo_seq"), None,
             "B4.3 dry_run 的回包 undo_seq 是 null（预演不产生撤销步骤）",
             "scene_write.cpp：dry_run 时 undo_seq 恒 0 → 序列化成 null")
    c.eq(res.get("applied"), 1, "B4.4 applied == 1")
    c.ok(not _has_node(rpc, name),
         "B4.5 dry_run 的 create 没有真的建出节点",
         "节点不存在", "节点被创建了",
         "dry_run 的含义：只回报计划，不改世界")


def _group_b5_non_undoable(c: Checker, rpc):
    """B5：批次里有 undo=false 的 fs.write → 整次回滚被否决。"""
    # 先单发一次 fs.write 探路：写不进 res:// 是环境问题（不是 tools.batch 的
    # 问题），那种情况下本组该 XFAIL 而不是红——否则一次权限配置错误会让
    # "不可撤销步骤否决回滚"这条断言永远无法被验证。
    probe = f"batch_probe_{int(time.time()) % 100000}.txt"
    probe_path = f"res://{probe}"
    ok_probe, res_probe = call_tool(rpc, "fs.write",
                                    {"path": probe_path, "content": "batch probe\n"})
    if not ok_probe:
        c.xfail(False, "B5 前置：fs.write 能写 res://（本组其余断言依赖它）",
                "ok=true", _describe(ok_probe, res_probe),
                ref="specs/tools/resource.toml fs.write（path 接受 res://）",
                reason="环境无法写 res://，验不了不可撤销步骤的否决语义")
        return
    c.ok(True, "B5 前置：fs.write 能写 res://", "ok=true", "ok=true")

    created = _uniq("B5")
    target = f"batch_undo_{int(time.time()) % 100000}.txt"
    calls = [
        _create_item(created),
        {"name": "fs.write", "args": {"path": f"res://{target}", "content": "x\n"}},
        _bad_delete_item(),
    ]
    ok, res = batch_call(rpc, calls)
    try:
        if not c.ok(ok, "B5 含 fs.write 的批量调用本身成功", "ok=true",
                    _describe(ok, res)):
            return

        c.eq(res.get("applied"), 2, "B5.1 applied == 2（create + fs.write 都成功）")
        c.eq(res.get("stopped_at"), 2, "B5.2 stopped_at == 2（第三条失败）")
        c.eq(res.get("rolled_back"), False,
             "B5.3 rolled_back == false（有不可撤销步骤 → 否决回滚）",
             "契约：只有 undo=true 且真产生撤销步骤的能被回滚")
        c.eq(res.get("rolled_back_count"), 0,
             "B5.4 rolled_back_count == 0（一个都没退，不是退了一部分）",
             "不做'尽力回滚'：那会留下既非全成也非全退的中间态")
        c.eq(res.get("non_undoable"), [1],
             "B5.5 non_undoable == [1]（fs.write 那条的下标）",
             "已生效却撤不回来的步骤下标")
        c.eq(res.get("partial"), True,
             "B5.6 partial == true（批停了，步骤仍生效）")
        c.ok(_has_node(rpc, created),
             "B5.7 被否决回滚时 create 的节点仍在（没有偷偷退一半）",
             "节点在", "节点不在")
    finally:
        # 探测文件与批次文件都不在撤销栈上，必须自己删。
        for n in (probe, target):
            try:
                (RES_ROOT / n).unlink(missing_ok=True)
            except OSError:
                pass


# ===========================================================================
# B6..B7：信封错误（一条都不执行）
# ===========================================================================

def _group_b6_envelope_errors(c: Checker, rpc):
    """B6：信封/参数不成立 → -32602，整批一条都不执行。"""
    cases = [
        ("B6.1 calls 为空数组 → -32602", {"calls": []}, "calls"),
        ("B6.2 calls 不是数组 → -32602", {"calls": "not-an-array"}, "calls"),
        ("B6.3 atomic 不是布尔 → -32602",
         {"calls": [{"name": "scene.tree.get", "args": {}}], "atomic": "yes"}, "atomic"),
        ("B6.4 缺 calls → -32602", {}, "calls"),
    ]
    for label, params, want_param in cases:
        ok, res = rpc.try_call(BATCH_METHOD, params)
        if not c.ok(not ok, label, "-32602", _describe(ok, res),
                    "错误面只有 invalid_params(-32602)"):
            continue
        c.eq(getattr(res, "code", None), E_INVALID_PARAMS,
             f"{label}（错误码精确匹配）")
        c.eq((getattr(res, "data", None) or {}).get("param"), want_param,
             f"{label}（data.param 指出哪个字段）")

    # 33 条：上限是 32，多一条整批拒。
    too_many = [{"name": "scene.tree.get", "args": {}} for _ in range(MAX_BATCH_CALLS + 1)]
    ok, res = rpc.try_call(BATCH_METHOD, {"calls": too_many})
    if c.ok(not ok, "B6.5 33 条 → -32602（超出 32 上限）", "-32602",
            _describe(ok, res), "specs/protocol.toml：calls 的 max = 32"):
        c.eq(getattr(res, "code", None), E_INVALID_PARAMS, "B6.6 33 条的错误码是 -32602")
        data = getattr(res, "data", None) or {}
        c.eq(data.get("max"), MAX_BATCH_CALLS, "B6.7 data.max == 32")
        c.eq(data.get("got"), MAX_BATCH_CALLS + 1, "B6.8 data.got == 33")

    # 正好 32 条要能通过信封校验（上限是闭区间）。用非变更工具，验完不收拾。
    exactly = [{"name": "scene.tree.get", "args": {}} for _ in range(MAX_BATCH_CALLS)]
    ok, res = batch_call(rpc, exactly)
    if c.ok(ok, "B6.9 正好 32 条被接受（上限是闭区间）", "ok=true", _describe(ok, res)):
        c.eq(res.get("applied"), MAX_BATCH_CALLS, "B6.10 32 条全部执行成功")


def _group_b7_preflight(c: Checker, rpc):
    """B7：元素形状错 → 整批一条都不执行（连前面合法的也不执行）。"""
    cases = [
        ("B7.1 calls[1] 不是对象 → -32602",
         [{"name": "scene.tree.get", "args": {}}, "not-an-object"], "calls", 1),
        ("B7.2 calls[0].args 不是对象 → -32602",
         [{"name": "scene.tree.get", "args": "oops"}], "args", 0),
        ("B7.3 calls[0].dry_run 不是布尔 → -32602",
         [{"name": "scene.tree.get", "dry_run": "x"}], "dry_run", 0),
    ]
    for label, calls, want_param, want_index in cases:
        ok, res = rpc.try_call(BATCH_METHOD, {"calls": calls})
        if not c.ok(not ok, label, "-32602", _describe(ok, res),
                    "信封错误在执行前整批拒"):
            continue
        c.eq(getattr(res, "code", None), E_INVALID_PARAMS, f"{label}（错误码）")
        data = getattr(res, "data", None) or {}
        c.eq(data.get("param"), want_param, f"{label}（data.param）")
        c.eq(data.get("index"), want_index, f"{label}（data.index 指向出错的元素）")

    # 关键：预检必须发生在**执行前**。放一条合法 create 在坏元素前面，若它被执行
    # 了，节点就会出现在场景里——那说明"整批拒"是假的（先跑后拒）。
    name = _uniq("B7")
    calls = [_create_item(name), {"name": "scene.node.delete", "args": "oops"}]
    ok, res = rpc.try_call(BATCH_METHOD, {"calls": calls})
    c.ok(not ok, "B7.4 前置合法 + 后续形状错 → 整批被拒", "-32602",
         _describe(ok, res))
    c.ok(not _has_node(rpc, name),
         "B7.5 被拒的批里那条合法 create 没有执行（预检真的在跑之前）",
         "节点不存在", "节点被创建了",
         "先跑一半再回滚是让调用方为拼写错误付撤销栈的代价")


# ===========================================================================
# B8：收尾
# ===========================================================================

def _group_b8_cleanup(c: Checker, rpc, baseline_names):
    """B8：把测试造的东西撤干净，场景回到基线。

    撤一步、看一眼，而不是"盲撤 N 步"：撤销栈是**共享的**，盲撤会把上一条历史
    （可能是别的套件留下的、也可能是用户的 Ctrl+Z 历史）一起吃掉，于是 B8.2
    「基线一个都没少」会因为收尾手太重而变红——那是测试自己在破坏场景。
    """
    undo_error = None
    for _ in range(80):
        here = _scene_names(rpc)
        if here is not None and not any(isinstance(n, str) and n.startswith(BATCH_PREFIX)
                                       for n in here):
            break  # 自己造的东西已经没了：到此为止，不要再往前撤
        ok, res = call_tool(rpc, "editor.undo", {"steps": 1, "agent_only": True})
        if not ok:
            if isinstance(res, RpcError) and (res.data or {}).get("reason") == "nothing_to_undo":
                break
            undo_error = _describe(ok, res)
            break
        if ((res or {}).get("result") or {}).get("undone") == 0:
            break

    names = _scene_names(rpc)
    if names is None:
        c.ok(False, "B8 收尾后能读到场景树", "scene.tree.get 成功", "失败")
        return
    leftovers = [n for n in names if isinstance(n, str) and n.startswith(BATCH_PREFIX)]
    c.ok(not leftovers, "B8.1 收尾后没有测试残留节点（场景回到基线）",
         "无残留", leftovers, "测试必须自己收尸，否则下一次跑就不干净")
    c.ok(baseline_names.issubset(set(names)),
         "B8.2 基线节点一个都没少（回滚没误伤）",
         "基线全在", sorted(baseline_names - set(names)))
    if undo_error is not None:
        c.warn("B8.3 收尾时 editor.undo 报错", undo_error)


# ===========================================================================
# 套件装配
# ===========================================================================

def run_batch_suite(host: str, port: int, c: Checker) -> None:
    ws, rpc, _hello = open_write_session(host, port)
    try:
        names = _scene_names(rpc)
        baseline = set(n for n in (names or []) if isinstance(n, str))

        def group(title, fn, *args):
            try:
                fn(c, rpc, *args)
            except Exception as e:  # noqa: BLE001
                c.ok(False, f"{title}：未抛异常", "正常返回",
                     f"{type(e).__name__}: {e}",
                     "真引擎模式下抛异常＝契约没被满足（不是测试写法问题）")

        group("B1 全成功", _group_b1_all_success)
        group("B2 失败回滚", _group_b2_rollback_on_failure)
        group("B3 atomic=false", _group_b3_no_atomic)
        group("B4 dry_run 透传", _group_b4_dry_run)
        group("B5 不可撤销步骤", _group_b5_non_undoable)
        group("B6 信封错误", _group_b6_envelope_errors)
        group("B7 结构预检", _group_b7_preflight)
        group("B8 收尾", _group_b8_cleanup, baseline)
    finally:
        try:
            ws.close()
        except Exception:  # noqa: BLE001
            pass


# ===========================================================================
# --self-test：纯静态契约校验（不开服务端）
# ===========================================================================

def _self_test_protocol(c: Checker) -> None:
    with PROTOCOL_TOML.open("rb") as fh:
        doc = tomllib.load(fh)
    methods = doc.get("method") or []
    names = [m.get("name") for m in methods]

    c.ok(BATCH_METHOD in names, "--self-test：protocol.toml 声明了 tools.batch",
         BATCH_METHOD, names, "specs/protocol.toml [[method]]")
    if BATCH_METHOD not in names:
        return

    idx = names.index(BATCH_METHOD)
    c.eq(names[idx - 1] if idx > 0 else None, "tools.call",
         "--self-test：tools.batch 紧跟在 tools.call 之后",
         "方法名常量由生成器按 [[method]] 顺序发出，插入位置决定生成的常量顺序")

    entry = methods[idx]
    c.eq(list(entry.get("params") or []), ["calls", "atomic"],
         "--self-test：params == [calls, atomic]", "冻结契约（m00001）")
    c.eq(set(entry.get("result") or []), set(BATCH_RESULT_KEYS),
         "--self-test：result 的七个键与测试常量一致")
    c.eq(entry.get("thread"), "main", "--self-test：thread == main",
         "批量要写场景，必须主线程")

    params = {p.get("name"): p for p in (entry.get("param") or [])}
    calls_p = params.get("calls") or {}
    c.eq(calls_p.get("min"), 1, "--self-test：calls.min == 1")
    c.eq(calls_p.get("max"), MAX_BATCH_CALLS,
         "--self-test：calls.max == 32（与 C++ 的 kMaxBatchCalls 同值）")
    c.eq(calls_p.get("type"), "array", "--self-test：calls.type == array")
    atomic_p = params.get("atomic") or {}
    c.eq(atomic_p.get("type"), "bool", "--self-test：atomic.type == bool")
    c.eq(atomic_p.get("default"), True, "--self-test：atomic.default == true")

    # 每个 params/result 名字都要有一条带 type + description 的逐字段说明。
    for key in ("calls", "calls[].name", "calls[].args", "calls[].dry_run", "atomic"):
        spec = params.get(key) or {}
        c.ok(bool(spec.get("type")) and bool(spec.get("description")),
             f"--self-test：param `{key}` 带 type 与 description",
             "两者都非空", {k: spec.get(k) for k in ("type", "description")},
             "specs/tools/*.toml 的逐字段风格")
    returns = {r.get("name"): r for r in (entry.get("return") or [])}
    c.eq(set(returns.keys()), set(BATCH_RESULT_KEYS),
         "--self-test：[[method.return]] 覆盖全部七个回包键")
    for name in BATCH_RESULT_KEYS:
        spec = returns.get(name) or {}
        c.ok(bool(spec.get("type")) and bool(spec.get("description")),
             f"--self-test：return `{name}` 带 type 与 description",
             "两者都非空", {k: spec.get(k) for k in ("type", "description")})


def _self_test_cpp(c: Checker) -> None:
    src_batch = BATCH_CPP.read_text(encoding="utf-8")
    src_disp = DISPATCHER_CPP.read_text(encoding="utf-8")
    src_h = DISPATCHER_H.read_text(encoding="utf-8")
    src_gen = ERRORS_GEN_H.read_text(encoding="utf-8")

    c.ok('kMethodToolsBatch = "tools.batch";' in src_gen,
         "--self-test：errors.gen.h 有 kMethodToolsBatch 常量",
         'kMethodToolsBatch = "tools.batch";', "缺失",
         "方法名字面量只许出现在生成物里（gen-protocol.py 产出）")
    c.ok("kMethodToolsBatch" in src_disp,
         "--self-test：dispatcher.cpp 的 _route 用 rpc::kMethodToolsBatch 分派",
         "出现该常量", "不出现",
         "手写方法名字符串会绕过生成物，必须用常量")
    c.ok("_method_tools_batch" in src_h,
         "--self-test：dispatcher.h 声明了 _method_tools_batch", "有声明", "无声明")
    c.ok(f"kMaxBatchCalls = {MAX_BATCH_CALLS}" in src_batch,
         "--self-test：dispatcher_batch.cpp 的 kMaxBatchCalls == 32", "32", "不一致",
         "改契约必须同改 C++ 侧上限（dispatch 读不到 toml）")
    for key in sorted(BATCH_RESULT_KEYS):
        c.ok(f'out["{key}"]' in src_batch,
             f'--self-test：回包写了 out["{key}"]', "有", "缺",
             "七个键一个都不能少")
    c.ok('String::utf8("editor.undo")' in src_batch,
         "--self-test：回滚走 editor.undo 工具（不是直接摸 UndoService）",
         "有", "缺",
         "dispatch/ 不 include undo_seam.h（layout.toml 依赖方向）")
    c.ok("_method_tools_call" in src_batch,
         "--self-test：批量复用 _method_tools_call（results[i] 同形的来源）",
         "有", "缺")
    c.ok("dispatcher_batch.cpp" in DISPATCH_README.read_text(encoding="utf-8"),
         "--self-test：dispatch/README.md 文件表登记了 dispatcher_batch.cpp",
         "有", "缺", "新文件必须进 README 文件表")


def run_self_test() -> int:
    print("=" * 72)
    print("tools.batch 契约 self-test（纯静态：specs + C++ 源码，不依赖引擎）")
    print("=" * 72)
    c = Checker("self-test")

    for title, fn in (("protocol.toml", _self_test_protocol), ("C++ 侧", _self_test_cpp)):
        try:
            fn(c)
        except Exception as e:  # noqa: BLE001
            c.ok(False, f"self-test[{title}]：未抛异常", "正常返回", f"{type(e).__name__}: {e}")
    return c.summary()


def run_against_engine(host: str, port: int) -> int:
    print("=" * 72)
    print(f"tools.batch 契约验收（真引擎 {host}:{port}，需要 --agent-write 起）")
    print("=" * 72)
    c = Checker("真引擎", real=True)
    run_batch_suite(host, port, c)
    return c.summary()


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(
        description="tools.batch 契约验收（默认连真引擎；--self-test 只做静态契约校验）")
    ap.add_argument("--self-test", action="store_true",
                    help="不依赖引擎：校验 specs/protocol.toml 与 C++ 常量/回包键")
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