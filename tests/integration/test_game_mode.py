# -*- coding: utf-8 -*-
"""游戏模式（不带 ``--editor``）：模块在**真游戏进程**里要能干净活着。

这一套是 2026-11-18 那次崩溃的回归网。崩溃本身很朴素：``TOOLS_ENABLED``
是编译期开关，``--editor`` 是运行期开关；我们带 ``/DTOOLS_ENABLED`` 编译，
于是编辑器 API 在游戏进程里也被编译进来了，而 ``EditorNode`` 单例只在
编辑器启动路径上创建（``editor/editor_interface.cpp`` 的转发方法全是
``EditorNode::get_singleton()->...`` 裸解引用）。事件中枢每帧调
``_install_sources()``，进去第一站就撞上它 → 0xC0000005。

它能活这么久，是因为**所有集成测试都带 ``--editor``**（``run_engine.py``
早年只造了编辑器那条命令）。所以这一套的关键不是"再测一遍工具"，而是
"用一个不带 ``--editor`` 的进程跑，并断言它活着"。

用法：
    python test_game_mode.py --host 127.0.0.1 --port 4151   # 连游戏模式引擎
    python test_game_mode.py --self-test                    # 不需要引擎
    python run_engine.py --tests game                       # 起引擎并跑

断言依据（都是可观测事实，不是"当前实现快照"）：

1. ``agent.hello`` 的 ``mode`` 必须是 ``game``——这是客户端唯一能分辨
   "我连的是编辑器还是游戏" 的信息，它错了后面所有判断都会错。
2. ``tools.list`` 里**不得**出现任何 ``editor.*`` 能力位的工具。游戏进程里
   它们全体依赖 ``EditorNode``，露出来就是"看得见但一调就崩"。
3. 后端工具照旧可用：``scene.tree.get`` / ``engine.info`` / ``fs.read``
   ——"在游戏里干活"就是这个意思。
4. 依赖撤销栈的写工具（``scene.node.create`` 等）在游戏模式必须隐藏：
   ``EditorUndoRedoManager`` 同样只在编辑器里创建，``undo=True`` 的工具
   由 ``is_undo_available()`` 自动降级。游戏里没有撤销栈，就该说没有。
5. 确认门在游戏模式同样成立：``fs.write`` 覆盖已存在文件回 ``-32012`` 且带
   ``data.confirm_request``，带 ``params.confirm`` 重试才成功。这条顺带证明
   "确认门只依赖 dispatcher，不依赖编辑器"。
"""

import argparse
import json
import sys
import time
from pathlib import Path

for _s in (sys.stdout, sys.stderr):
    try:
        _s.reconfigure(encoding="utf-8")
    except (AttributeError, OSError):
        pass

sys.path.insert(0, str(Path(__file__).resolve().parent))  # noqa: E402

from m3_helpers import (  # noqa: E402
    E_CONFIRM,
    E_INVALID_PARAMS,
    E_TOOL_NOT_VISIBLE,
    Checker,
    call_tool,
)
from ws_client import (  # noqa: E402
    PROTOCOL_VERSION,
    JsonRpcClient,
    WSClient,
)

# ---------------------------------------------------------------------------
# 契约常量（改这些就是在改契约）
# ---------------------------------------------------------------------------

# 游戏模式 **写档** 启动时该看见的全部工具。
#
# 为什么写死一份名单而不是"数个数"：数量对不上时，一份名单能直接指出多了
# 谁、少了谁；只数个数只能告诉你"不对"。名单来自 specs/tools/*.toml 里
# capability 不以 editor. 开头的那些，按 tier 过滤后的结果。
#
# 只读档（不带 --agent-write）是这份名单去掉 fs.write / resource.reimport /
# resource.reimport_all 三个 —— 因此断言里对这三个单独标了 capability。
# script.create / script.patch 的能力位也是 fs.write，跟着 fs.write 一起只在写档出现。
GAME_TOOLS = (
    # engine.read
    "engine.classdb.describe",
    "engine.info",
    "engine.stats",
    "audio.bus.list",
    # engine.read（日志读取；来源是 user://logs/ 下的文件，与编辑器无关）
    "logs.list",
    "logs.read",
    # render.read（注意：能力位是 render.read，不是 editor.ui.*，
    # 所以它出现在游戏模式里是对的；实现里已有 is_editor 分支）
    "editor_ui.screenshot",
    "render.screenshot",
    # fs
    "fs.read",
    "fs.write",
    "fs.delete",
    "script.create",
    "script.patch",
    # resource
    "resource.info",
    "resource.list",
    "resource.get",
    "resource.set",
    "resource.load",
    "resource.save",
    "resource.create",
    "resource.release",
    "resource.material.get",
    "resource.material.set",
    "resource.material.texture",
    "resource.reimport",
    "resource.reimport_all",
    "audio.layout.save",
    "audio.layout.load",
    # scene.read
    "animation.list",
    "animation.keyframe.list",
    "scene.node.find",
    "scene.node.get",
    "scene.tree.get",
    "tilemap.get_cell",
    "gridmap.get_cell",
    # script.read（只解析，不执行）
    "script.check",
    # scene.write（undo=false 的运行状态工具；tilemap/gridmap 的 set_cell 与
    # paint 是 undo=true，游戏里没有撤销栈，不在这份名单里）
    "animation.play",
    "animation.seek",
    "animation.stop",
    "animation.queue",
    "animation.blend",
    "audio.bus.set",
    "audio.bus.create",
    "audio.bus.delete",
    "audio.effect.add",
    "audio.effect.remove",
    "audio.effect.set",
    # runtime 读侧（scene.read / engine.read）。runtime 的控制/注入类
    # （time.set / action.press / action.release）需要 engine.control / input，
    # 只读档与写档都不给，所以不在这份名单里；它们在 --tests runtime 里测。
    "runtime.action.list",
    "runtime.state.get",
)

# 写档比只读档多出来的（capability 属于写能力位，且 undo=false）。
GAME_WRITE_ONLY = ("fs.write", "fs.delete", "script.create", "script.patch",
                   "resource.set", "resource.save", "resource.create",
                   "resource.material.set", "resource.material.texture",
                   "resource.reimport", "resource.reimport_all",
                   "audio.layout.save", "audio.layout.load",
                   "animation.play", "animation.seek", "animation.stop",
                   "animation.queue", "animation.blend",
                   "audio.bus.set", "audio.bus.create", "audio.bus.delete",
                   "audio.effect.add", "audio.effect.remove", "audio.effect.set")

# 游戏模式里必须**不出现**的能力位前缀。editor.* 全体依赖 EditorNode；
# 漏一个，agent 就会去调一个必然 -32603 或崩的工具。
GAME_FORBIDDEN_CAPABILITY_PREFIX = "editor."

# 依赖撤销栈的写工具（undo=True）：游戏进程没有 EditorUndoRedoManager，
# 它们必须不可见，而不是"看得见但报错"。
GAME_UNDO_TOOLS = (
    "scene.node.create",
    "scene.node.set",
    "scene.node.delete",
    "scene.node.reparent",
    "scene.signal.connect",
    "tilemap.set_cell",
    "tilemap.paint",
    "gridmap.set_cell",
    "gridmap.paint",
    "editor.undo",
)

# 编辑器专属工具抽样（能力位 editor.ui.* / editor.scene 等）。
GAME_EDITOR_TOOLS = (
    "editor_ui.state.snapshot",
    "editor_ui.selection.get",
    "editor_ui.command.list",
    "editor.scene.open",
    "editor.undo",
)

# 覆盖确认门用的临时文件。**不能**拿 main.tscn 试覆盖：那会真把夹具改坏
# （后面所有套件都读它）。自己造一个再覆盖自己，收尾删掉。
SCRATCH = "res://_gm_scratch.txt"
HINT_WRITE = ("游戏模式这套要在游戏进程里写文件："
              "run_engine.py --tests game 会自动带 --agent-write。")


# ---------------------------------------------------------------------------
# 起手
# ---------------------------------------------------------------------------


def _params(ev):
    p = ev.get("params")
    return p if isinstance(p, dict) else {}


def open_session(host, port, timeout=20.0):
    """握手时**省掉** requested_capabilities，拿启动档全集。

    game 这套要验证"启动档给了什么"，主动申请子集只会让断言变松。
    """
    ws = WSClient(host, port, timeout=timeout)
    ws.connect()
    rpc = JsonRpcClient(ws, default_timeout_ms=30000)
    hello = rpc.call("agent.hello", {
        "protocol_version": str(PROTOCOL_VERSION),
        "client": {"name": "dsh-game-mode", "version": "0.1.0"},
        "token": "dev",
    })
    return ws, rpc, hello


def _tool_names(rpc):
    return list(rpc.call("tools.list", {"detail": "names"}).get("tools") or [])


def _tool_surface(rpc):
    return list(rpc.call("tools.list", {}).get("tools") or [])


# ---------------------------------------------------------------------------
# 组
# ---------------------------------------------------------------------------


def _preamble(c, hello):
    c.eq(hello.get("mode"), "game",
         "G1 hello 的 mode 是 game（客户端靠它分辨连的是谁）",
         "specs/protocol.toml agent.hello → mode: editor|game")
    caps = list(hello.get("capabilities") or [])
    c.ok(bool(caps), "G2 启动档给了能力位（空集说明启动档没生效）",
         ">0 个", len(caps))


def _group_g_surface(c, rpc):
    names = _tool_names(rpc)
    surface = _tool_surface(rpc)

    editor_caps = [t for t in surface
                   if str(t.get("capability", "")).startswith(GAME_FORBIDDEN_CAPABILITY_PREFIX)]
    c.eq([t["name"] for t in editor_caps], [],
         "G3 tools.list 里没有 editor.* 能力位的工具（游戏进程里它们全都依赖 EditorNode）")

    missing = [n for n in GAME_TOOLS if n not in names]
    c.eq(missing, [], "G4 游戏模式该有的后端工具一个不少")
    extra = [n for n in names if n not in GAME_TOOLS]
    c.eq(extra, [], "G5 也没有多出来的（多出来的通常是漏了某条过滤）")
    c.eq(len(names), len(GAME_TOOLS), "G6 工具数与名单一致")

    by_name = {t["name"]: t for t in surface}
    for n in GAME_WRITE_ONLY:
        t = by_name.get(n)
        c.ok(t is not None, f"G7 {n} 在写档可见（它是 undo=False 的写工具）",
             "在名单里", "缺了")

    # 编辑器专属工具必须**连名字都不出现**：tools.list 是 agent 推断边界的
    # 唯一来源，露出来它就会去调。
    for n in GAME_EDITOR_TOOLS:
        c.ok(n not in names, f"G8 {n} 在游戏模式不可见", "不在", "出现了")

    # 依赖撤销栈的写工具：游戏进程没有撤销栈，它们必须隐藏。
    for n in GAME_UNDO_TOOLS:
        c.ok(n not in names, f"G9 {n} 因 undo=True 被隐藏（游戏里没有撤销栈）",
             "不在", "出现了——游戏模式会调到一个永远报错的工具")


def _group_h_backend(c, rpc):
    ok, res = call_tool(rpc, "scene.tree.get", {"depth": 3, "limit": 50})
    c.ok(ok, "H1 scene.tree.get 在游戏进程可用",
         "成功", res.message if not ok else "")
    if ok:
        nodes = (res.get("result") or {}).get("nodes") or []
        c.ok(len(nodes) >= 5, "H2 读到了真场景树", ">=5 节点", len(nodes))
        paths = [n.get("path") for n in nodes if isinstance(n, dict)]
        # 树根自己的路径就是 "/root"（没有斜尾），它也是合法逻辑路径；
        # 只有"不是 /root 也不是 /root/..."的才算编辑器实例号路径。
        c.eq([p for p in paths
              if not (p == "/root" or str(p).startswith("/root/"))], [],
             "H3 路径都是 /root 逻辑路径（不是编辑器实例号路径）")

    ok, res = call_tool(rpc, "engine.info", {})
    c.ok(ok, "H4 engine.info 可用（引擎自述在任何进程都该有）",
         "成功", res.message if not ok else "")

    ok, res = call_tool(rpc, "fs.read", {"path": "res://project.godot"})
    c.ok(ok, "H5 fs.read 能读项目文件", "成功", res.message if not ok else "")

    ok, res = call_tool(rpc, "resource.list", {"limit": 20})
    c.ok(ok, "H6 resource.list 可用", "成功", res.message if not ok else "")


def _group_i_editor_tools(c, rpc):
    # 编辑器工具在游戏模式必须回 tool_not_visible（-32005），
    # 而不是崩、也不是 -32603 内部错误。
    for n in GAME_EDITOR_TOOLS:
        ok, res = call_tool(rpc, n, {})
        if ok:
            c.ok(False, f"I1 调用 {n} 应被拒", "不可见", "居然成功了")
            continue
        c.eq(getattr(res, "code", None), E_TOOL_NOT_VISIBLE,
             f"I1 调用 {n} 回 tool_not_visible")
        c.ok(not str(getattr(res, "message", "")).startswith("-32603"),
             f"I2 {n} 的错误不是 internal_error", "非 -32603",
             getattr(res, "message", ""))

    for n in GAME_UNDO_TOOLS:
        ok, res = call_tool(rpc, n, {"handle": 1})
        c.ok(not ok and getattr(res, "code", None) == E_TOOL_NOT_VISIBLE,
             f"I3 调用 {n} 回 tool_not_visible（不是崩、也不是别的错）",
             E_TOOL_NOT_VISIBLE, getattr(res, "code", None))


def _group_j_confirm(c, rpc):
    """确认门只依赖 dispatcher：游戏模式里它必须照旧工作。

    这条同时是"两条确认门互相死锁"那次事故的回归——工具若自己造令牌，
    这里会看到"带 token 重试还是 -32012"。
    """
    body = "gm-scratch-v1\n"
    ok, res = call_tool(rpc, "fs.write", {"path": SCRATCH, "content": body})
    c.ok(ok, "J1 首次写新文件不需要确认", "成功", res.message if not ok else "")

    # 覆盖已存在的文件：必须 -32012，且带 confirm_request（缺了会被
    # dispatcher 判成"工具实现错误"→ -32603）。
    ok, res = call_tool(rpc, "fs.write", {"path": SCRATCH, "content": "gm-scratch-v2\n"})
    c.ok(not ok, "J2 覆盖已存在文件被拦下", "失败", "居然成功")
    if not ok:
        c.eq(getattr(res, "code", None), E_CONFIRM,
             "J3 错误码是 confirmation_required")
        data = getattr(res, "data", None) or {}
        c.ok(bool(data.get("confirm_request")),
             "J4 回包带 confirm_request（缺了 dispatcher 会翻成 -32603）",
             "非空", data.get("confirm_request"))
        token = data.get("confirm_token")
        c.ok(bool(token), "J5 dispatcher 签发了令牌", "非空", token)
        if token:
            ok2, res2 = call_tool(rpc, "fs.write", {"path": SCRATCH,
                                                    "content": "gm-scratch-v2\n"},
                                  confirm=token)
            c.ok(ok2, "J6 带 params.confirm 重试就真的写进去了",
                 "成功", res2.message if not ok2 else "")
            if ok2:
                ok3, res3 = call_tool(rpc, "fs.read", {"path": SCRATCH})
                c.ok(ok3 and body not in str((res3.get("result") or {}).get("content", "")),
                     "J7 文件内容真的被换掉了", "新内容", "还是旧内容")

    # dry_run 不拦风险：预演永远可用。
    ok, res = call_tool(rpc, "fs.write", {"path": SCRATCH, "content": "x"}, dry_run=True)
    c.ok(ok, "J8 覆盖的 dry_run 预演不需要签字", "成功", res.message if not ok else "")


# 注：fs.delete 现在存在了，但临时文件仍由 run_against_engine 的 finally 直接
# 在磁盘上删掉——测试清理不该依赖被测工具，否则工具坏了会留下垃圾。


# ---------------------------------------------------------------------------
# 入口
# ---------------------------------------------------------------------------


GROUPS = [
    ("G 工具面", _group_g_surface),
    ("H 后端工具可用", _group_h_backend),
    ("I 编辑器工具不可见", _group_i_editor_tools),
    ("J 确认门在游戏模式同样成立", _group_j_confirm),
]


def run_against_engine(host, port):
    c = Checker("游戏模式", real=True)
    try:
        ws, rpc, hello = open_session(host, port)
    except Exception as e:  # noqa: BLE001
        c.ok(False, "连接并完成 agent.hello", "握手成功",
             f"{type(e).__name__}: {e}", HINT_WRITE)
        return c.summary()

    try:
        _preamble(c, hello)
        for title, fn in GROUPS:
            print(f"\n-- {title} --")
            try:
                fn(c, rpc)
            except Exception as e:  # noqa: BLE001 —— 单组崩溃记一条失败
                c.ok(False, f"{title}：未抛异常", "正常返回",
                     f"{type(e).__name__}: {e}")
    finally:
        # 临时文件留在夹具里会让下一次跑撞"文件已存在"，也会让
        # check-layout 报未登记文件。
        fixtures = Path(__file__).resolve().parent.parent / "fixtures"
        try:
            (fixtures / SCRATCH.replace("res://", "")).unlink()
        except OSError:
            pass
        try:
            ws.close()
        except Exception:  # noqa: BLE001
            pass
    return c.summary()


def run_self_test():
    """不连引擎的自检：常量自洽 + 名单本身没有矛盾。"""
    c = Checker("游戏模式自检", real=False)

    c.ok(len(GAME_TOOLS) == 49, "写档名单是 49 个工具", 49, len(GAME_TOOLS))
    c.eq(len(set(GAME_TOOLS)), len(GAME_TOOLS), "名单无重复")

    for n in GAME_WRITE_ONLY:
        c.ok(n in GAME_TOOLS, f"{n} 在写档名单里", "在", "不在")
    for n in GAME_EDITOR_TOOLS:
        c.ok(n not in GAME_TOOLS, f"{n} 不在游戏模式名单里", "不在", "在")
    for n in GAME_UNDO_TOOLS:
        c.ok(n not in GAME_TOOLS, f"{n} 不在游戏模式名单里（依赖撤销栈）", "不在", "在")

    # 名单里不能混进 editor.* 能力位的东西 —— 但这需要 capability 信息，
    # 自检只能做前缀层面的粗筛（工具名的 editor. 前缀）。
    sugar = [n for n in GAME_TOOLS if n.startswith("editor.")]
    c.eq(sugar, [], "名单里没有 editor. 前缀的工具名")

    c.ok(PROTOCOL_VERSION >= 1, "协议版本可读", ">=1", PROTOCOL_VERSION)
    c.ok(SCRATCH.startswith("res://") and SCRATCH.endswith(".txt"),
         "覆盖确认门的临时文件在 res:// 下（才能过沙箱）", "res://*.txt", SCRATCH)
    c.ok(E_CONFIRM == -32012, "确认门错误码是 -32012", -32012, E_CONFIRM)
    c.ok(E_TOOL_NOT_VISIBLE == -32005, "工具不可见错误码是 -32005",
         -32005, E_TOOL_NOT_VISIBLE)
    c.ok(E_INVALID_PARAMS == -32602, "参数错误码是 -32602", -32602, E_INVALID_PARAMS)
    return c.summary()


def main(argv=None):
    parser = argparse.ArgumentParser(description="游戏模式集成测试（不带 --editor）")
    parser.add_argument("--self-test", action="store_true",
                        help="不连引擎，只验证本文件常量")
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=4151)
    args = parser.parse_args(argv)

    if args.self_test:
        return run_self_test()
    return run_against_engine(args.host, args.port)


if __name__ == "__main__":
    sys.exit(main())
