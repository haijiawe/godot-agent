# -*- coding: utf-8 -*-
"""运行时闭环（``runtime.*``）：agent 能不能**自证跑得对**。

前面所有套件证明的是"改得动"：文件写进去了、场景树改了、撤销能回退。
但它们全都看不见**正在跑的游戏**——改了脚本之后它到底动没动、响应不响应输入、
时间是不是真的在走，此前一律靠人肉开窗口看。这一套补的就是这一环：

  冻结时钟 → 观察量停住（而进程还在跑）
  注入动作 → 观察量增长
  松开动作 → 增长停止
  读实时状态 → 拿到帧号、时间缩放、主场景与节点属性

被测项目是 ``tests/fixtures_runtime``（不是 ``tests/fixtures``：后者的场景结构被
编辑器侧断言绑死，而且那边只在编辑器进程里用）。它自己每帧累计三个量：
``frame_count``（每帧 +1）、``elapsed``（每帧加 delta）、``press_count``
（每帧轮询 ``Input.is_action_pressed("jump")``）。

用法：
    python test_runtime.py --host 127.0.0.1 --port 4153   # 连游戏模式引擎
    python test_runtime.py --self-test                    # 不需要引擎
    python run_engine.py --tests runtime                  # 起引擎并跑

为什么要用游戏模式（不带 ``--editor``）启动：``runtime.time.set`` /
``runtime.action.press`` 控制的是**当前进程的 SceneTree**。在编辑器进程里调它们，
冻住的是编辑器自己、输入打进的是编辑器 UI——事实层的"用不上"。所以 dispatcher
把它们在编辑器进程里隐藏了（``Dispatcher::_is_visible`` 的第三道门槛），这一套
只在游戏进程里跑得通。
"""

import argparse
import os
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path

for _s in (sys.stdout, sys.stderr):
    try:
        _s.reconfigure(encoding="utf-8")
    except (AttributeError, OSError):
        pass

sys.path.insert(0, str(Path(__file__).resolve().parent))  # noqa: E402

from m3_helpers import (  # noqa: E402
    E_INVALID_PARAMS,
    E_NOT_FOUND,
    E_TOOL_NOT_VISIBLE,
    Checker,
    call_tool,
)
from ws_client import PROTOCOL_VERSION, JsonRpcClient, WSClient  # noqa: E402

# ---------------------------------------------------------------------------
# 契约常量
# ---------------------------------------------------------------------------

# specs/tools/runtime.toml 里的全部工具。写死名单而不是数个数：名单能指出多了谁、
# 少了谁；只数个数只能告诉你"不对"。
RUNTIME_READ_TOOLS = ("runtime.state.get", "runtime.action.list")
RUNTIME_CONTROL_TOOLS = ("runtime.time.set", "runtime.action.press", "runtime.action.release",
                         "runtime.step")
RUNTIME_TOOLS = RUNTIME_READ_TOOLS + RUNTIME_CONTROL_TOOLS

# 控制/注入类工具在编辑器进程里必须不可见（dispatcher 第三道门槛）。
# 这一组只在 --editor 的进程里断言；本套默认跑游戏进程。
EDITOR_HIDDEN = RUNTIME_CONTROL_TOOLS

# 被测项目（run_engine.py --tests runtime 会把它当 --project）。
PROJECT = Path(__file__).resolve().parent.parent / "fixtures_runtime"
SPEC = Path(__file__).resolve().parent.parent.parent / "specs" / "tools" / "runtime.toml"

# 编辑器侧可见性探针用的项目（不用 fixtures_runtime：那边没有 main.tscn 之外的编辑器语义，
# 而这里要的只是"一个能起的编辑器进程"）。
EDITOR_PROJECT = Path(__file__).resolve().parent.parent / "fixtures"

MAIN = "/root/Main"
WATCHED = ("frame_count", "elapsed", "press_count")
ACTION = "jump"


# ---------------------------------------------------------------------------
# 起手
# ---------------------------------------------------------------------------


def open_session(host, port, timeout=20.0):
    """握手时省掉 requested_capabilities，拿启动档全集。

    runtime 的控制/注入工具要危险能力位（engine.control / input），
    run_engine.py --tests runtime 会给引擎加 --agent-allow-danger；
    主动申请子集只会让"启动档到底给了什么"变得不可验证。
    """
    ws = WSClient(host, port, timeout=timeout)
    ws.connect()
    rpc = JsonRpcClient(ws, default_timeout_ms=30000)
    hello = rpc.call("agent.hello", {
        "protocol_version": str(PROTOCOL_VERSION),
        "client": {"name": "dsh-runtime", "version": "0.1.0"},
        "token": "dev",
    })
    return ws, rpc, hello


def _names(rpc):
    return list(rpc.call("tools.list", {"detail": "names"}).get("tools") or [])


def _snap(rpc):
    """读一次被观测节点的三个量，返回 (props, missing_properties)。"""
    ok, res = call_tool(rpc, "runtime.state.get",
                        {"paths": [MAIN], "properties": list(WATCHED)})
    if not ok:
        return None, res
    body = (res or {}).get("result") or {}
    nodes = body.get("nodes") or []
    props = (nodes[0].get("properties") if nodes else {}) or {}
    return props, body.get("missing_properties")


# ---------------------------------------------------------------------------
# 组
# ---------------------------------------------------------------------------


def _group_surface(c, hello, rpc):
    c.eq(hello.get("mode"), "game",
         "S1 hello.mode 是 game（runtime 控制类工具只在游戏进程有意义）",
         "specs/protocol.toml agent.hello → mode")
    names = _names(rpc)
    missing = [n for n in RUNTIME_TOOLS if n not in names]
    c.ok(not missing, "S2 六个 runtime 工具全部可见（危险档启动）", "0 缺失", missing,
         "specs/tools/runtime.toml")
    extra = [n for n in names if n.startswith("runtime.") and n not in RUNTIME_TOOLS]
    c.ok(not extra, "S3 没有名单外的 runtime.* 工具（清单与规格同步）", [], extra)


def _group_actions(c, rpc):
    ok, res = call_tool(rpc, "runtime.action.list", {"filter": "jum"})
    c.ok(ok, "A1 runtime.action.list 可调", True, res, "specs/tools/runtime.toml")
    body = (res or {}).get("result") or {} if ok else {}
    actions = list(body.get("actions") or [])
    c.ok(ACTION in actions, "A2 夹具项目的动作 jump 出现在列表里", ACTION, actions,
         "specs/tools/runtime.toml")
    c.ok(body.get("total_matched", 0) >= 1, "A3 total_matched 至少 1", ">=1",
         body.get("total_matched"))

    ok, res = call_tool(rpc, "runtime.action.list", {"filter": "no_such_action_zzz"})
    body = (res or {}).get("result") or {} if ok else {}
    c.ok(ok and not (body.get("actions") or []),
         "A4 过滤到不存在的名字时返回空列表而不是报错", "[]", body.get("actions"))

    # 参数类型错误（filter 必须是字符串）要被参数校验拦下，而不是静默忽略。
    ok, res = call_tool(rpc, "runtime.action.list", {"filter": 123})
    c.ok((not ok) and getattr(res, "code", None) == E_INVALID_PARAMS,
         "A5 filter 类型错误回 -32602", E_INVALID_PARAMS,
         getattr(res, "code", None), "specs/protocol.toml invalid_params")


def _group_state(c, rpc):
    ok, res = call_tool(rpc, "runtime.state.get")
    c.ok(ok, "T1 runtime.state.get 可调（不带参数只回 meta）", True, res)
    meta = ((res or {}).get("result") or {}).get("meta") or {}
    for key in ("frame", "time_scale", "effective_time_scale", "frozen", "paused", "main_scene"):
        c.ok(key in meta, f"T2 meta 带 {key}", True, key in meta, "specs/tools/runtime.toml")
    c.eq(meta.get("main_scene"), "res://main.tscn",
         "T3 meta.main_scene 是被测项目的主场景", "specs/tools/runtime.toml")
    c.ok(isinstance(meta.get("frame"), int) and meta["frame"] >= 0,
         "T4 meta.frame 是非负整数", "int >= 0", meta.get("frame"))

    props, missing = _snap(rpc)
    c.ok(props is not None, "T5 读节点属性不报错", True, missing)
    for key in WATCHED:
        c.ok(key in (props or {}), f"T6 节点属性含 {key}", True, (props or {}).get(key),
             "tests/fixtures_runtime/main.gd")

    # 不存在的属性要如实报出来，不能静默变成 null
    ok, res = call_tool(rpc, "runtime.state.get",
                        {"paths": [MAIN], "properties": ["definitely_not_a_prop"]})
    body = (res or {}).get("result") or {} if ok else {}
    miss = list(body.get("missing_properties") or [])
    c.ok(any(m.get("property") == "definitely_not_a_prop" for m in miss if isinstance(m, dict)),
         "T7 节点上不存在的属性进 missing_properties", "含 definitely_not_a_prop", miss,
         "specs/tools/runtime.toml")


def _group_clock(c, rpc):
    # 1. 时间在走：frame 涨、elapsed 涨
    p1, _ = _snap(rpc)
    time.sleep(0.45)
    p2, _ = _snap(rpc)
    c.ok((p2 or {}).get("frame_count", 0) > (p1 or {}).get("frame_count", 0),
         "C1 未冻结时 frame_count 增长", ">前值",
         ((p1 or {}).get("frame_count"), (p2 or {}).get("frame_count")))
    c.ok((p2 or {}).get("elapsed", 0) > (p1 or {}).get("elapsed", 0),
         "C2 未冻结时 elapsed 增长", ">前值",
         ((p1 or {}).get("elapsed"), (p2 or {}).get("elapsed")))

    # 2. 冻结：elapsed 必须**完全**停住，而 frame_count 继续涨
    ok, res = call_tool(rpc, "runtime.time.set", {"frozen": True})
    body = (res or {}).get("result") or {} if ok else {}
    c.ok(ok and body.get("frozen") is True, "C3 冻结成功且回 frozen=true", True,
         (ok, body), "specs/tools/runtime.toml")
    c.eq(body.get("effective_time_scale"), 0.0,
         "C4 冻结后 effective_time_scale 是 0（时间真的停了）",
         "specs/tools/runtime.toml")

    a, _ = _snap(rpc)
    time.sleep(0.45)
    b, _ = _snap(rpc)
    c.eq((b or {}).get("elapsed"), (a or {}).get("elapsed"),
         "C5 冻结期间 elapsed 完全不变（时间被冻住）",
         "specs/tools/runtime.toml runtime.time.set")
    c.ok((b or {}).get("frame_count", 0) > (a or {}).get("frame_count", 0),
         "C6 冻结期间 frame_count 仍增长（进程没死，只是时间停了）", ">前值",
         ((a or {}).get("frame_count"), (b or {}).get("frame_count")))

    # 3. 解冻
    ok, res = call_tool(rpc, "runtime.time.set", {"frozen": False, "scale": 1.0})
    body = (res or {}).get("result") or {} if ok else {}
    c.ok(ok and body.get("frozen") is False, "C7 解冻成功", True, (ok, body))
    c.eq(body.get("time_scale"), 1.0, "C8 解冻后 time_scale 回到 1.0",
         "specs/tools/runtime.toml")

    # 4. dry_run 只回报、不动手
    ok, res = call_tool(rpc, "runtime.time.set", {"scale": 0.25}, dry_run=True)
    body = (res or {}).get("result") or {} if ok else {}
    c.ok(ok and body.get("time_scale") == 0.25,
         "C9 dry_run 回报 would-be 的 0.25", 0.25, body.get("time_scale"))
    ok2, res2 = call_tool(rpc, "runtime.state.get")
    meta = ((res2 or {}).get("result") or {}).get("meta") or {}
    c.eq(meta.get("time_scale"), 1.0,
         "C10 dry_run 之后实际 time_scale 仍是 1.0（没动手）", "specs/tools/runtime.toml")


def _group_step(c, rpc, host, port):
    """runtime.step：async 工具必须立刻返回，帧真的过去，事件真的到。"""
    sub = rpc.call("agent.subscribe", {"events": ["task.progress", "task.finished"],
                                       "min_interval_ms": 0})
    c.eq(set(sub.get("unavailable") or []), set(),
         "S1 task.* 事件有采集源（unavailable 为空）", str(sub.get("unavailable")))

    before, _ = _snap(rpc)
    start_n = len(rpc.notifications)
    t0 = time.monotonic()
    ok, res = call_tool(rpc, "runtime.step", {"frames": 10})
    call_ms = (time.monotonic() - t0) * 1000.0
    body = (res or {}).get("result") or {} if ok else {}
    task_id = body.get("task_id")
    c.ok(ok and isinstance(task_id, str) and task_id.startswith("t"),
         "S2 runtime.step 立刻返回 task_id", "tN", (ok, body), "specs/tools/runtime.toml")
    c.ok(call_ms < 500.0, "S3 调用本身不阻塞（异步，不等帧）", "<500ms",
         f"{call_ms:.1f}ms", "同步实现会等 10 帧，通常 >100ms")

    events = []
    deadline = time.monotonic() + 5.0
    while time.monotonic() < deadline:
        rpc.call("agent.stats", {})
        events = [n for n in rpc.notifications[start_n:]
                  if n.get("method") in ("task.progress", "task.finished")
                  and (n.get("params") or {}).get("id") == task_id]
        if any(n.get("method") == "task.finished" for n in events):
            break
        time.sleep(0.03)

    progress = [n for n in events if n.get("method") == "task.progress"]
    finished = [n for n in events if n.get("method") == "task.finished"]
    c.ok(bool(progress), "S4 收到 task.progress", ">=1 条", len(progress),
         "TaskQueue::_emit_progress")
    if progress:
        c.eq((progress[0].get("params") or {}).get("phase"), "runtime.step",
             "S5 progress.phase = runtime.step",
             "specs/protocol.toml task.progress")
        dones = [(p.get("params") or {}).get("done") for p in progress]
        c.ok(dones == sorted(dones), "S6 progress.done 单调不减", "有序", dones)
        c.eq((progress[0].get("params") or {}).get("done"), 0,
             "S7 首条 progress 是 done=0（确认任务被接收）",
             str((progress[0].get("params") or {}).get("done")))
    c.eq(len(finished), 1, "S8 恰好一条 task.finished", str(len(finished)))
    if finished:
        fin = finished[0].get("params") or {}
        c.eq(fin.get("ok"), True, "S9 task.finished.ok = true", str(fin.get("ok")))
        c.ok("error" not in fin, "S10 成功完成不带 error 字段", "无 error", fin)

    after, _ = _snap(rpc)
    delta = (after or {}).get("frame_count", 0) - (before or {}).get("frame_count", 0)
    c.ok(delta >= 10, "S11 任务完成后 frame_count 至少增加 10", ">=10", delta,
         "帧门控必须一帧只记一次")

    ok, res = call_tool(rpc, "runtime.step", {"frames": 5}, dry_run=True)
    body = (res or {}).get("result") or {} if ok else {}
    c.ok(ok and body.get("would_wait") is True and "task_id" not in body,
         "S12 dry_run 不提交任务、只回 would_wait", "would_wait=true", (ok, body))

    for bad in (0, 601):
        ok, res = call_tool(rpc, "runtime.step", {"frames": bad})
        c.eq(getattr(res, "code", None), E_INVALID_PARAMS,
             f"S13 frames={bad} 回 invalid_params",
             str(getattr(res, "code", None)))

    # 客户端断连 = 对这条连接来说任务被取消。队列必须继续安全推进/丢弃，
    # 不能因为订阅者没了就崩。
    ws2, rpc2, _ = open_session(host, port)
    ok, res = call_tool(rpc2, "runtime.step", {"frames": 120})
    c.ok(ok, "S14 第二条连接能提交长任务", True, (ok, res))
    ws2.close()
    time.sleep(0.5)
    ws3, rpc3, hello3 = open_session(host, port)
    c.eq(hello3.get("mode"), "game",
         "S15 断连取消观察者后引擎仍活着（能重新握手）",
         "specs/protocol.toml agent.hello → mode")
    ws3.close()


def _group_input(c, rpc):
    before, _ = _snap(rpc)
    ok, res = call_tool(rpc, "runtime.action.press", {"action": ACTION})
    body = (res or {}).get("result") or {} if ok else {}
    c.ok(ok and body.get("pressed") is True, "I1 按下 jump 成功且回 pressed=true", True,
         (ok, body), "specs/tools/runtime.toml")
    time.sleep(0.45)
    during, _ = _snap(rpc)
    c.ok((during or {}).get("press_count", 0) > (before or {}).get("press_count", 0),
         "I2 按下期间 press_count 增长（游戏真的读到了这个动作）", ">前值",
         ((before or {}).get("press_count"), (during or {}).get("press_count")))

    ok, res = call_tool(rpc, "runtime.action.release", {"action": ACTION})
    body = (res or {}).get("result") or {} if ok else {}
    c.ok(ok and body.get("pressed") is False, "I3 松开 jump 成功且回 pressed=false", True,
         (ok, body), "specs/tools/runtime.toml")
    time.sleep(0.35)
    after1, _ = _snap(rpc)
    time.sleep(0.35)
    after2, _ = _snap(rpc)
    c.eq((after2 or {}).get("press_count"), (after1 or {}).get("press_count"),
         "I4 松开后 press_count 不再增长（动作真的松开了）",
         "specs/tools/runtime.toml runtime.action.release")

    # 不存在的动作：报 NotFound 并给出可用动作数的线索，而不是静默成功
    ok, res = call_tool(rpc, "runtime.action.press", {"action": "no_such_action_zzz"})
    c.ok((not ok) and getattr(res, "code", None) == E_NOT_FOUND,
         "I5 按不存在的动作回 -32007", E_NOT_FOUND, getattr(res, "code", None),
         "specs/protocol.toml not_found")
    c.ok("no_such_action_zzz" in (getattr(res, "message", "") or ""),
         "I6 报错文本带上了那个动作名（人能看出错在哪）", "含动作名",
         getattr(res, "message", ""))

    # 收尾：确保动作松开，不把状态留给别的用例
    call_tool(rpc, "runtime.action.release", {"action": ACTION})


def _group_editor_hidden(c):
    """编辑器进程里：控制/注入类工具必须隐藏，读侧必须可见。

    为什么要自起一台引擎：本套默认连的是游戏进程，而这道门槛只在编辑器里触发。
    走 M4 那套"另起一台一次性引擎"的范式（DSH_ENGINE_EXE 由 run_engine.py 传）。
    """
    exe = os.environ.get("DSH_ENGINE_EXE")
    if not exe or not Path(exe).is_file():
        c.warn("E0 跳过编辑器侧可见性检查（没有 DSH_ENGINE_EXE）",
               "直接跑 test_runtime.py 时正常；用 run_engine.py --tests runtime 会带上")
        return

    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()

    # 需要危险能力位，否则控制类工具是"能力位不够"而不是"编辑器进程隐藏"，
    # 两者都表现为不可见，测不出区别。
    import tomllib
    caps_toml = Path(__file__).resolve().parent.parent.parent / "specs" / "capabilities.toml"
    groups = tomllib.loads(caps_toml.read_text(encoding="utf-8"))["group"]
    caps = []
    for key in ("read", "ui", "write", "danger"):
        caps.extend(groups[key].keys())
    caps.append("engine.reflect.create")

    log_fd, log_name = tempfile.mkstemp(prefix="runtime-editor-", suffix=".log")
    log = os.fdopen(log_fd, "wb")
    proc = subprocess.Popen(
        [exe, "--headless", "--editor", "--path", str(EDITOR_PROJECT),
         str(EDITOR_PROJECT / "main.tscn"), "--quit-after", "3000",
         "--agent-port", str(port), "--agent-token", "dev", "--agent-allow-danger"],
        stdout=log, stderr=subprocess.STDOUT)
    ws = None
    try:
        deadline = time.time() + 60.0
        up = False
        while time.time() < deadline:
            if proc.poll() is not None:
                break
            try:
                with socket.create_connection(("127.0.0.1", port), timeout=0.3):
                    up = True
                    break
            except OSError:
                time.sleep(0.15)
        if not c.ok(up, "E1 编辑器进程起来了（一次性引擎）", True, up):
            return
        ws = WSClient("127.0.0.1", port, timeout=20.0)
        ws.connect()
        rpc = JsonRpcClient(ws, default_timeout_ms=30000)
        hello = rpc.call("agent.hello", {
            "protocol_version": str(PROTOCOL_VERSION),
            "client": {"name": "dsh-runtime-editor", "version": "0.1.0"},
            "requested_capabilities": caps,
            "token": "dev",
        })
        c.eq(hello.get("mode"), "editor", "E2 这台引擎确实是 editor 模式",
             "specs/protocol.toml agent.hello → mode")
        names = _names(rpc)
        for tool in EDITOR_HIDDEN:
            c.ok(tool not in names,
                 f"E3 编辑器进程里 {tool} 不可见（会冻住编辑器自己）", "not in tools.list",
                 tool in names, "dispatch/dispatcher.cpp _is_visible 第三道门槛")
        for tool in RUNTIME_READ_TOOLS:
            c.ok(tool in names, f"E4 编辑器进程里读侧 {tool} 仍可见", "in tools.list",
                 tool in names, "specs/tools/runtime.toml")
        ok, res = call_tool(rpc, "runtime.state.get")
        c.ok(ok, "E5 编辑器里 runtime.state.get 可调（读的是编辑器自己的树）", True,
             getattr(res, "code", None))
        ok, res = call_tool(rpc, "runtime.action.press", {"action": ACTION})
        c.ok((not ok) and getattr(res, "code", None) == E_TOOL_NOT_VISIBLE,
             "E6 编辑器里调 runtime.action.press 回 -32005 而不是真注入",
             E_TOOL_NOT_VISIBLE, getattr(res, "code", None),
             "specs/protocol.toml tool_not_visible")
    finally:
        if ws is not None:
            try:
                ws.close()
            except Exception:
                pass
        try:
            proc.wait(timeout=30)
        except subprocess.TimeoutExpired:
            proc.kill()
        log.close()
        try:
            os.unlink(log_name)
        except OSError:
            pass


# ---------------------------------------------------------------------------
# 自检（不需要引擎）
# ---------------------------------------------------------------------------


def run_self_test() -> int:
    c = Checker("runtime self-test", real=False)

    raw = SPEC.read_text(encoding="utf-8")
    # TOML 里键是右对齐的（"name        = ..."），所以先归一空白再看。
    text = " ".join(raw.split())
    for name in RUNTIME_TOOLS:
        c.ok(f'name = "{name}"' in text, f"自检 S1 规格里有 {name}", True,
             f'name = "{name}"' in text, "specs/tools/runtime.toml")
    c.eq(len(RUNTIME_TOOLS), 6, "自检 S2 名单是 6 个工具")
    c.eq(len(set(RUNTIME_TOOLS)), 6, "自检 S3 名单无重复")

    # 能力位：控制类必须落在危险档（否则游戏模式里根本不可见，整套测试会莫名全红）
    danger_caps = ("engine.control", "input")
    for cap in danger_caps:
        c.ok(f'capability = "{cap}"' in text,
             f"自检 S4 规格声明了能力位 {cap}", True, cap,
             "specs/capabilities.toml [group.danger]")
    c.ok("scene.read" in text, "自检 S5 读侧复用 scene.read（不新增能力位）", True, "scene.read")
    c.ok("engine.read" in text, "自检 S6 动作列表复用 engine.read", True, "engine.read")

    # 错误码常量与契约一致
    c.eq(E_NOT_FOUND, -32007, "自检 S7 not_found 是 -32007",
         "specs/protocol.toml not_found")
    c.eq(E_INVALID_PARAMS, -32602, "自检 S8 invalid_params 是 -32602",
         "specs/protocol.toml invalid_params")
    c.eq(E_TOOL_NOT_VISIBLE, -32005, "自检 S9 tool_not_visible 是 -32005",
         "specs/protocol.toml tool_not_visible")

    # 被测项目必须真的声明了 jump 动作与三个观察量
    proj = (PROJECT / "project.godot").read_text(encoding="utf-8")
    c.ok("jump={" in proj.replace(" ", ""), "自检 S10 夹具项目声明了 jump 动作", True,
         "jump" in proj, "tests/fixtures_runtime/project.godot")
    gd = (PROJECT / "main.gd").read_text(encoding="utf-8")
    for var in WATCHED:
        c.ok(var in gd, f"自检 S11 main.gd 暴露 {var}", True, var,
             "tests/fixtures_runtime/main.gd")
    c.ok('is_action_pressed("jump")' in gd,
         "自检 S12 main.gd 轮询 jump（注入走 Input 状态，不伪造事件）", True,
         'is_action_pressed("jump")' in gd)

    # 编辑器里必须隐藏控制类工具（dispatcher 第三道门槛的静态见证：能力位都是危险位，
    # 而运行时门槛按 is_editor_hint() 再隐藏一次）
    c.eq(set(EDITOR_HIDDEN), set(RUNTIME_CONTROL_TOOLS),
         "自检 S13 编辑器隐藏名单 = 四个控制/注入/步进工具")

    print(f"\n自检：{c.passed} 通过 / {len(c.failures)} 失败")
    return 0 if not c.failures else 1


# ---------------------------------------------------------------------------
# main
# ---------------------------------------------------------------------------


def main() -> int:
    ap = argparse.ArgumentParser(description="runtime.* 运行时闭环测试")
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=4153)
    ap.add_argument("--self-test", action="store_true", help="不需要引擎，只校验常量与夹具")
    args = ap.parse_args()

    if args.self_test:
        return run_self_test()

    c = Checker("runtime 运行时闭环", real=True)
    ws, rpc, hello = open_session(args.host, args.port)
    try:
        print("=== S 工具面 ===")
        _group_surface(c, hello, rpc)
        print("=== A 动作列表 ===")
        _group_actions(c, rpc)
        print("=== T 实时状态 ===")
        _group_state(c, rpc)
        print("=== C 时钟 ===")
        _group_clock(c, rpc)
        print("=== S 步进 ===")
        _group_step(c, rpc, args.host, args.port)
        print("=== I 输入注入 ===")
        _group_input(c, rpc)
    finally:
        try:
            ws.close()
        except Exception:
            pass

    print("=== E 编辑器进程可见性 ===")
    _group_editor_hidden(c)
    total = c.passed + len(c.failures)
    print(f"\n结果：通过 {c.passed} / 失败 {len(c.failures)} / 警告 {c.warned}（共 {total}）")
    if c.failures:
        for name in c.failures:
            print(f"  FAIL {name}")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
