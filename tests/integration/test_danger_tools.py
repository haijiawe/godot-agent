# -*- coding: utf-8 -*-
"""P1 危险/反射工具族：fs.delete、settings.set、run.scene、quit、
engine.script.eval、engine.classdb.call / set。

真引擎（``run_engine.py --tests p1`` 会自动用 ``--agent-allow-all`` 启动）：
反射 call/set 只在 full 档可见，其余工具在危险档也能看见。

用法：
    python test_danger_tools.py --host 127.0.0.1 --port 4161
    python test_danger_tools.py --self-test
"""

import argparse
import shutil
import sys
from pathlib import Path

for _s in (sys.stdout, sys.stderr):
    try:
        _s.reconfigure(encoding="utf-8")
    except (AttributeError, OSError):
        pass

sys.path.insert(0, str(Path(__file__).resolve().parent))

from m3_helpers import (  # noqa: E402
    E_CONFIRM,
    E_INVALID_PARAMS,
    E_NOT_FOUND,
    E_PRECONDITION,
    Checker,
    call_tool,
)
from ws_client import JsonRpcClient, WSClient  # noqa: E402

NEW_TOOLS = (
    "fs.delete",
    "engine.settings.set",
    "editor.run.scene",
    "engine.quit",
    "engine.script.eval",
    "engine.classdb.call",
    "engine.classdb.set",
)

FULL_TOOLS = 104  # full 档在编辑器里可见 104 个：危险档 102 + engine.classdb.call/set
DANGER_TOOLS = 102  # 危险档在编辑器里可见 102 个（P13 新增 3 个 T1/T2 写工具）
FIXTURES = Path(__file__).resolve().parent.parent / "fixtures"
DELETE_DIR = FIXTURES / "p1_delete_dir"


def open_full_session(host, port):
    ws = WSClient(host, port, timeout=20.0)
    ws.connect()
    rpc = JsonRpcClient(ws, default_timeout_ms=30000)
    hello = rpc.call("agent.hello", {
        "protocol_version": 1,
        "client_name": "dsh-p1-tests",
        "client_version": "0.1.0",
        "token": "dev",
    })
    return ws, rpc, hello


def _invoke(rpc, name, args, dry_run=None):
    return call_tool(rpc, name, args, dry_run=dry_run)


def _result(payload):
    return (payload or {}).get("result") or {}


def _preamble(c, rpc):
    listing = rpc.call("tools.list", {})
    tools = listing.get("tools") or []
    names = [t.get("name") for t in tools]
    c.eq(len(tools), FULL_TOOLS, "full 档工具总数 = 104")
    missing = [n for n in NEW_TOOLS if n not in names]
    c.eq(missing, [], "P1 七个工具全部可见")
    by_name = {t.get("name"): t for t in tools}
    for name in ("engine.classdb.call", "engine.classdb.set"):
        t = by_name.get(name) or {}
        c.eq(t.get("tier"), "T3", f"{name} tier=T3")
        c.eq(t.get("capability"), "engine.reflect.call" if name.endswith(".call")
             else "engine.reflect.write", f"{name} 能力位正确")
        c.eq(t.get("undo"), False, f"{name} undo=false")


def _group_delete(c, rpc):
    path = "user://p1_delete_scratch.txt"
    ok, res = _invoke(rpc, "fs.write", {"path": path, "content": "p1\n"})
    c.ok(ok, "D1 准备文件", "成功", getattr(res, "message", ""))

    ok, res = _invoke(rpc, "fs.delete", {"path": path}, dry_run=True)
    c.ok(ok, "D2 删除 dry_run 可调用", "成功", getattr(res, "message", ""))
    c.eq(_result(res).get("would_delete"), True, "D3 dry_run 回 would_delete=true")

    ok, res = _invoke(rpc, "fs.delete", {"path": path})
    c.eq(None if ok else res.code, E_CONFIRM, "D4 真删未签字被拦 -32012")
    token = (getattr(res, "data", None) or {}).get("confirm_token")
    c.ok(bool(token), "D5 回包带 confirm_token", "非空", token)

    if token:
        ok, res = call_tool(rpc, "fs.delete", {"path": path}, confirm=token)
        c.ok(ok, "D6 带票真删成功", "成功", getattr(res, "message", ""))
        c.eq(_result(res).get("deleted"), True, "D7 回 deleted=true")
        c.eq(_result(res).get("deleted_files"), 1, "D8 回 deleted_files=1")
        ok, res = _invoke(rpc, "fs.read", {"path": path})
        c.eq(None if ok else res.code, E_NOT_FOUND, "D9 删后读不到")

    # 目录：不递归先拒，递归再签字删。
    DELETE_DIR.mkdir(parents=True, exist_ok=True)
    (DELETE_DIR / "child.txt").write_text("child\n", encoding="utf-8")
    ok, res = _invoke(rpc, "fs.delete", {"path": "res://p1_delete_dir"})
    c.eq(None if ok else res.code, E_PRECONDITION, "D10 目录未 recursive 被拒 -32011")
    c.eq((getattr(res, "data", None) or {}).get("reason"),
         "directory_requires_recursive", "D11 拒绝原因明确")

    ok, res = _invoke(rpc, "fs.delete", {"path": "res://p1_delete_dir", "recursive": True})
    c.eq(None if ok else res.code, E_CONFIRM, "D12 递归删目录需确认")
    token = (getattr(res, "data", None) or {}).get("confirm_token")
    if token:
        ok, res = call_tool(rpc, "fs.delete",
                            {"path": "res://p1_delete_dir", "recursive": True}, confirm=token)
        c.ok(ok, "D13 递归删目录成功", "成功", getattr(res, "message", ""))
        c.eq(_result(res).get("deleted_dirs"), 1, "D14 回 deleted_dirs=1")
        c.ok(not DELETE_DIR.exists(), "D15 目录真的从磁盘消失", "不存在", "仍存在")


def _group_settings(c, rpc):
    key = "application/config/name"
    ok, res = _invoke(rpc, "engine.settings.set",
                      {"key": key, "value": "P1Probe", "value_type": "string"}, dry_run=True)
    c.ok(ok, "S1 settings.set dry_run 可调用", "成功", getattr(res, "message", ""))
    old = _result(res).get("old_value")
    c.eq(_result(res).get("would_save"), True, "S2 dry_run 回 would_save=true")

    ok, res = _invoke(rpc, "engine.settings.set",
                      {"key": key, "value": "P1Probe", "value_type": "string", "save": False})
    c.eq(None if ok else res.code, E_CONFIRM, "S3 改设置未签字被拦 -32012")
    token = (getattr(res, "data", None) or {}).get("confirm_token")
    if token:
        ok, res = call_tool(rpc, "engine.settings.set",
                            {"key": key, "value": "P1Probe", "value_type": "string",
                             "save": False}, confirm=token)
        c.ok(ok, "S4 带票改设置成功（save=false）", "成功", getattr(res, "message", ""))
        c.eq(_result(res).get("new_value"), "P1Probe", "S5 new_value 正确")
        c.eq(_result(res).get("saved"), False, "S6 save=false 不落盘")

        # 复原：旧值来自 dry_run；用同一个确认门再签一次。
        ok, res = call_tool(rpc, "engine.settings.set",
                            {"key": key, "value": str(old), "value_type": "string",
                             "save": False})
        if not ok and getattr(res, "code", None) == E_CONFIRM:
            token2 = (getattr(res, "data", None) or {}).get("confirm_token")
            ok, res = call_tool(rpc, "engine.settings.set",
                                {"key": key, "value": str(old), "value_type": "string",
                                 "save": False}, confirm=token2)
        c.ok(ok, "S7 恢复旧值成功", "成功", getattr(res, "message", ""))
        c.eq(_result(res).get("new_value"), str(old), "S8 已恢复")

    ok, res = _invoke(rpc, "engine.settings.set",
                      {"key": key, "value": "maybe", "value_type": "bool"}, dry_run=True)
    c.eq(None if ok else res.code, E_INVALID_PARAMS, "S9 非法 bool 值被拒 -32602")


def _group_run_quit(c, rpc):
    ok, res = _invoke(rpc, "editor.run.scene", {"action": "run"}, dry_run=True)
    c.ok(ok, "R1 run dry_run 可调用", "成功", getattr(res, "message", ""))
    c.eq(_result(res).get("would_run"), True, "R2 dry_run 回 would_run=true")

    ok, res = _invoke(rpc, "editor.run.scene", {"action": "stop"}, dry_run=True)
    c.ok(ok, "R3 stop dry_run 可调用", "成功", getattr(res, "message", ""))

    ok, res = _invoke(rpc, "editor.run.scene", {"action": "stop"})
    c.eq(None if ok else res.code, E_CONFIRM, "R4 真 stop 未签字被拦")
    token = (getattr(res, "data", None) or {}).get("confirm_token")
    if token:
        ok, res = call_tool(rpc, "editor.run.scene", {"action": "stop"}, confirm=token)
        c.ok(ok, "R5 带票 stop 成功（本来就没在跑）", "成功", getattr(res, "message", ""))
        c.eq(_result(res).get("stopped"), True, "R6 回 stopped=true")

    ok, res = _invoke(rpc, "editor.run.scene", {"action": "bogus"}, dry_run=True)
    c.eq(None if ok else res.code, E_INVALID_PARAMS, "R7 非法 action 被拒 -32602")

    ok, res = _invoke(rpc, "engine.quit", {}, dry_run=True)
    c.ok(ok, "Q1 quit dry_run 可调用", "成功", getattr(res, "message", ""))
    c.eq(_result(res).get("would_quit"), True, "Q2 dry_run 回 would_quit=true")
    ok, res = _invoke(rpc, "engine.quit", {})
    c.eq(None if ok else res.code, E_CONFIRM, "Q3 真退出未签字被拦 -32012")
    # 不重试：真退出会让后面的断言全部没机会跑。


def _group_eval(c, rpc):
    ok, res = _invoke(rpc, "engine.script.eval", {"expression": "1+2*3"}, dry_run=True)
    c.ok(ok, "E1 eval dry_run 可调用", "成功", getattr(res, "message", ""))
    c.eq(_result(res).get("would_eval"), True, "E2 dry_run 回 would_eval=true")

    ok, res = _invoke(rpc, "engine.script.eval", {"expression": "1+2*3"})
    c.eq(None if ok else res.code, E_CONFIRM, "E3 真求值未签字被拦")
    token = (getattr(res, "data", None) or {}).get("confirm_token")
    if token:
        ok, res = call_tool(rpc, "engine.script.eval", {"expression": "1+2*3"}, confirm=token)
        c.ok(ok, "E4 带票求值成功", "成功", getattr(res, "message", ""))
        c.eq(_result(res).get("value"), 7, "E5 1+2*3 = 7")

    ok, res = _confirm_retry(rpc, "engine.script.eval",
                             {"expression": "a+b", "inputs": {"a": 2, "b": 5}})
    c.ok(ok, "E6 带 inputs 求值成功", "成功", getattr(res, "message", ""))
    c.eq(_result(res).get("value"), 7, "E7 a+b = 7")

    ok, res = _invoke(rpc, "engine.script.eval", {"expression": "1 +"}, dry_run=True)
    c.eq(None if ok else res.code, E_INVALID_PARAMS, "E8 语法错误在 dry_run 就被拒 -32602")


def _confirm_retry(rpc, name, args):
    ok, res = _invoke(rpc, name, args)
    if ok:
        return ok, res
    if getattr(res, "code", None) != E_CONFIRM:
        return ok, res
    token = (getattr(res, "data", None) or {}).get("confirm_token")
    if not token:
        return ok, res
    return call_tool(rpc, name, args, confirm=token)


def _group_reflect(c, rpc):
    ok, res = _invoke(rpc, "scene.tree.get", {"depth": 2})
    c.ok(ok, "F1 读场景树", "成功", getattr(res, "message", ""))
    nodes = _result(res).get("nodes") or []
    root = next((n for n in nodes if n.get("name") == "Main"), None)
    c.ok(root is not None, "F2 找到 Main 根节点", "存在", "缺失")
    if root is None:
        return
    h = root.get("handle")

    ok, res = _invoke(rpc, "engine.classdb.call", {"handle": h, "method": "get_class"}, dry_run=True)
    c.ok(ok, "F3 classdb.call dry_run 可调用", "成功", getattr(res, "message", ""))
    c.eq(_result(res).get("would_call"), True, "F4 dry_run 回 would_call=true")

    ok, res = _confirm_retry(rpc, "engine.classdb.call", {"handle": h, "method": "get_class"})
    c.ok(ok, "F5 带票调用 get_class 成功", "成功", getattr(res, "message", ""))
    c.eq(_result(res).get("value"), "Node3D", "F6 get_class 回 Node3D")

    ok, res = _invoke(rpc, "engine.classdb.call", {"handle": h, "method": "no_such_method"}, dry_run=True)
    c.eq(None if ok else res.code, E_NOT_FOUND, "F7 未知方法被拒 -32007")
    ok, res = _invoke(rpc, "engine.classdb.call", {"handle": 999999, "method": "get_class"}, dry_run=True)
    c.eq(None if ok else res.code, E_NOT_FOUND, "F8 假句柄被拒 -32007")
    ok, res = _invoke(rpc, "engine.classdb.call", {"handle": h, "method": "set_name"}, dry_run=True)
    c.eq(None if ok else res.code, E_INVALID_PARAMS, "F9 参数个数不足被拒 -32602")

    # set：String 属性，改完恢复。
    ok, res = _confirm_retry(rpc, "engine.classdb.set",
                             {"handle": h, "property": "name", "value": "P1Probe"})
    c.ok(ok, "F10 带票写 name 成功", "成功", getattr(res, "message", ""))
    c.eq(_result(res).get("new_value"), "P1Probe", "F11 new_value 正确")
    ok, res = _confirm_retry(rpc, "engine.classdb.set",
                             {"handle": h, "property": "name", "value": "Main"})
    c.ok(ok, "F12 恢复 name 成功", "成功", getattr(res, "message", ""))
    c.eq(_result(res).get("new_value"), "Main", "F13 已恢复 Main")

    ok, res = _invoke(rpc, "engine.classdb.set",
                      {"handle": h, "property": "no_such_property", "value": "x"}, dry_run=True)
    c.eq(None if ok else res.code, E_NOT_FOUND, "F14 未知属性被拒 -32007")

    # 对象属性：先 create 一个材质，再把句柄赋给 Box.material_override。
    ok, res = _confirm_retry(rpc, "engine.classdb.create", {"class": "StandardMaterial3D"})
    c.ok(ok, "F15 创建 StandardMaterial3D", "成功", getattr(res, "message", ""))
    mat = _result(res).get("handle")
    c.ok(bool(mat), "F16 材质句柄非空", "非空", mat)

    box = next((n for n in nodes if n.get("name") == "Box"), None)
    if box is None or not mat:
        c.ok(False, "F17 找到 Box 节点", "存在", "缺失")
        return
    bh = box.get("handle")

    ok, res = _confirm_retry(rpc, "engine.classdb.set",
                             {"handle": bh, "property": "material_override", "value": str(mat)})
    c.ok(ok, "F17 句柄赋给 material_override 成功", "成功", getattr(res, "message", ""))
    c.eq(_result(res).get("changed"), True, "F18 回 changed=true")

    ok, res = _invoke(rpc, "scene.node.get", {"handle": bh, "include_defaults": True})
    mat_ref = (_result(res).get("properties") or {}).get("material_override")
    c.ok(mat_ref is not None, "F19 回读 material_override 非空", "非空", mat_ref)

    ok, res = _confirm_retry(rpc, "engine.classdb.set",
                             {"handle": bh, "property": "material_override", "value": "null"})
    c.ok(ok, "F20 null 清空 material_override 成功", "成功", getattr(res, "message", ""))
    ok, res = _invoke(rpc, "scene.node.get", {"handle": bh, "include_defaults": True})
    c.eq((_result(res).get("properties") or {}).get("material_override"), None,
         "F21 清空后回读为 null")


def _group_p4_handles(c, rpc):
    """P4：资源句柄属性读写 + classdb.create 属性包/回滚。"""
    ok, res = _invoke(rpc, "engine.classdb.create", {
        "class": "StandardMaterial3D",
        "properties": {"albedo_color": "#ff0000", "shading_mode": 0},
    })
    c.ok(ok, "P4-1 带属性包创建 StandardMaterial3D 成功", "成功",
         getattr(res, "message", ""))
    mat = _result(res).get("handle")
    c.ok(bool(mat), "P4-2 返回材质句柄", "非空", mat)
    applied = _result(res).get("properties_applied") or []
    c.eq(sorted(applied), ["albedo_color", "shading_mode"],
         "P4-3 properties_applied 列出两个属性", str(applied))

    if not mat:
        return

    ok, res = _invoke(rpc, "resource.get", {
        "handle": mat, "properties": ["albedo_color", "no_such_p4_prop"]})
    body = _result(res)
    c.ok(ok, "P4-4 resource.get 成功", "成功", getattr(res, "message", ""))
    c.eq(body.get("class"), "StandardMaterial3D", "P4-5 class 正确")
    color = (body.get("properties") or {}).get("albedo_color")
    c.ok(isinstance(color, str) and color.lower().startswith("#ff0000"),
         "P4-6 属性包里的颜色真的写进了资源", "#ff0000...", color)
    c.eq(body.get("missing_properties"), ["no_such_p4_prop"],
         "P4-7 不存在的属性进 missing_properties")

    ok, res = _invoke(rpc, "resource.get", {"handle": mat})
    props = _result(res).get("properties") or {}
    c.ok("albedo_color" in props and len(props) > 3,
         "P4-8 省略 properties 时读全部属性", "albedo_color + >3", len(props))

    # 场景节点句柄必须被拒绝：资源工具不负责 Node3D.position。
    ok, res = _invoke(rpc, "scene.tree.get", {"depth": 2})
    nodes = _result(res).get("nodes") or []
    root = next((n for n in nodes if n.get("name") == "Main"), None)
    nh = (root or {}).get("handle")
    ok, res = _invoke(rpc, "resource.get", {"handle": nh})
    c.eq(None if ok else res.code, E_INVALID_PARAMS,
         "P4-9 场景节点句柄被 resource.get 拒 -32602")
    c.eq(((getattr(res, "data", None) or {}).get("expected")), "Resource",
         "P4-10 错误里写明 expected=Resource")

    # 写入必须确认；带票后真的改。
    ok, res = _invoke(rpc, "resource.set", {
        "handle": mat, "property": "albedo_color", "value": "#00ff00"})
    c.eq(None if ok else res.code, E_CONFIRM,
         "P4-11 不带票写资源回 -32012")
    token = (getattr(res, "data", None) or {}).get("confirm_token")
    c.ok(bool(token), "P4-12 回包带 confirm_token", "非空", token)
    if token:
        ok, res = call_tool(rpc, "resource.set",
                            {"handle": mat, "property": "albedo_color", "value": "#00ff00"},
                            confirm=token)
        body = _result(res)
        c.ok(ok and body.get("changed") is True, "P4-13 带票写资源成功", True,
             (ok, body))
        c.ok(str(body.get("new_value", "")).lower().startswith("#00ff00"),
             "P4-14 new_value 是改后的颜色", "#00ff00...", body.get("new_value"))

    ok, res = _invoke(rpc, "resource.set", {
        "handle": mat, "property": "no_such_p4_prop", "value": "1"}, dry_run=True)
    c.eq(None if ok else res.code, E_NOT_FOUND,
         "P4-15 未知属性被 resource.set 拒 -32007")

    ok, res = _invoke(rpc, "resource.set", {
        "handle": mat, "property": "albedo_color", "value": "not-a-color"}, dry_run=True)
    c.eq(None if ok else res.code, E_INVALID_PARAMS,
         "P4-16 类型不兼容被 resource.set 拒 -32602")
    c.eq(((getattr(res, "data", None) or {}).get("expected")), "Color",
         "P4-17 错误里写明 expected=Color")

    # 对象属性期望 Texture2D，给一个 BoxMesh 句柄 → 类不匹配。
    ok, res = _invoke(rpc, "engine.classdb.create", {"class": "BoxMesh"})
    box_h = _result(res).get("handle")
    if box_h:
        ok, res = _invoke(rpc, "resource.set", {
            "handle": mat, "property": "albedo_texture", "value": str(box_h)}, dry_run=True)
        c.eq(None if ok else res.code, E_INVALID_PARAMS,
             "P4-18 对象属性给错类句柄被拒 -32602")
        c.ok("Texture2D" in str((getattr(res, "data", None) or {}).get("expected", "")),
             "P4-19 错误里写明 expected 含 Texture2D", "Texture2D",
             (getattr(res, "data", None) or {}).get("expected"))

    # 只读属性拒绝，且失败后句柄数不变（对象已释放，没有半成品句柄）。
    before = rpc.call("agent.stats", {}).get("handles")
    ok, res = _invoke(rpc, "engine.classdb.create", {
        "class": "AnimationNodeStateMachine", "properties": {"current_state": "x"}})
    c.eq(None if ok else res.code, E_INVALID_PARAMS,
         "P4-20 classdb.create 拒绝只读属性 -32602")
    c.eq(((getattr(res, "data", None) or {}).get("property")), "current_state",
         "P4-21 错误里带 property=current_state")
    after = rpc.call("agent.stats", {}).get("handles")
    c.eq(after, before, "P4-22 只读属性失败后没有留下句柄（对象已释放）")

    # 部分失败回滚：合法属性在前、非法属性在后，整次创建必须失败且不留句柄。
    before = rpc.call("agent.stats", {}).get("handles")
    ok, res = _invoke(rpc, "engine.classdb.create", {
        "class": "StandardMaterial3D",
        "properties": {"albedo_color": "#0000ff", "definitely_no_such": 1}})
    c.eq(None if ok else res.code, E_INVALID_PARAMS,
         "P4-23 属性包部分失败整次创建失败 -32602")
    after = rpc.call("agent.stats", {}).get("handles")
    c.eq(after, before, "P4-24 部分失败后没有孤儿对象（句柄数不变）")


def run_against_engine(host, port):
    c = Checker("P1 危险/反射工具", real=True)
    ws = None
    try:
        ws, rpc, hello = open_full_session(host, port)
        c.eq(len(hello.get("capabilities") or []), 1, "full 档 hello 回一个通配能力位")
        _preamble(c, rpc)
        _group_delete(c, rpc)
        _group_settings(c, rpc)
        _group_run_quit(c, rpc)
        _group_eval(c, rpc)
        _group_reflect(c, rpc)
        _group_p4_handles(c, rpc)
    except Exception as e:  # noqa: BLE001
        c.ok(False, f"运行异常：{type(e).__name__}: {e}", "无异常", str(e))
    finally:
        if ws is not None:
            try:
                ws.close()
            except Exception:  # noqa: BLE001
                pass
        if DELETE_DIR.exists():
            shutil.rmtree(DELETE_DIR, ignore_errors=True)
    return c.summary()


def run_self_test():
    c = Checker("P1 自检", real=False)
    c.eq(len(NEW_TOOLS), 7, "P1 工具清单是 7 个")
    c.eq(len(set(NEW_TOOLS)), 7, "P1 工具清单无重复")
    c.ok(all("." in n for n in NEW_TOOLS), "工具名都是点分")
    c.eq(FULL_TOOLS - DANGER_TOOLS, 2, "full 比危险档多 2 个（classdb.call/set）")
    return c.summary()


def main(argv=None):
    parser = argparse.ArgumentParser(description="P1 危险/反射工具族集成测试")
    parser.add_argument("--self-test", action="store_true")
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=4141)
    args = parser.parse_args(argv)
    if args.self_test:
        return run_self_test()
    return run_against_engine(args.host, args.port)


if __name__ == "__main__":
    sys.exit(main())
