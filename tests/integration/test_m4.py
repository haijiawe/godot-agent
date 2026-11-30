# -*- coding: utf-8 -*-
"""M4 事件流：9 条事件在真引擎上真的能收全。

真引擎（必须用写档启动，``run_engine.py --tests m4`` 会自动带 ``--agent-write``）。

用法：
    python test_m4.py --host 127.0.0.1 --port 4141      # 连真引擎
    python test_m4.py --self-test                       # 不需要引擎
    python run_engine.py --tests m4                     # 起引擎并跑

断言的是**可观测事实**，跑不过就是实现有问题：

1. ``agent.subscribe`` 报的 ``unavailable`` 必须是空的——9 条事件都有采集源。
   这一条专门防回溯：task.* 曾经因为"没有异步任务队列"被登记成无源，
   队列落地后若忘了改，这里会红。
2. ``engine.ready`` 在"先订阅、后触发"的顺序下必须能收到（只发一次的语义
   要求它把机会留给第一个订阅者，而不是开机就丢掉）。
3. ``log`` 的 text 必须非空且不是 Latin-1 乱码——空字符串是 vformat 拿
   va_list 当普通实参的旧 bug，``å·¥`` 是中文字面量没走 String::utf8 的旧 bug。
4. ``task.progress`` / ``task.finished`` 必须成对、id 一致、done 单调、
   首帧 done=0。
5. ``engine.shutting_down`` 只能由引擎自己正常退出触发——所以放在最后一组，
   用 ``editor/file_quit`` 真的把它退掉，然后断言"收到事件且连接被关闭"。
   这条也是 destructive 确认门的端到端用例。
"""

import argparse
import json
import os
import socket
import struct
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
    Checker,
)
from ui_helpers import UiSession  # noqa: E402
from ws_client import (  # noqa: E402
    OP_BINARY,
    PROTOCOL_VERSION,
    ConnectionClosed,
    JsonRpcClient,
    WSClient,
)

# specs/protocol.toml 的 [[event]] 全表。顺序照 spec，不照实现。
EVENTS = (
    "scene.changed",
    "scene.file_changed",
    "editor.selection_changed",
    "editor.state_changed",
    "engine.ready",
    "engine.shutting_down",
    "log",
    "task.progress",
    "task.finished",
)

BAD_SCENE = "res://_m4_bad.tscn"
# 一个真能被导入的资源（tests/fixtures/icon.svg，随夹具一起提交）。
#
# 为什么必须**事先存在**而不是测试里现写：EditorFileSystem 的资源树是扫出来的，
# 运行期用 fs.write 写进去的文件在 headless 下不会被自动扫到（实测等 10 秒仍
# 看不到），而 reimport_all 走的就是这棵树。所以夹具里要预置一个可导入资源，
# 它会在首帧扫描时被登记并生成 .import 旁文件。
ICON_SVG = "res://icon.svg"
BAD_SCENE_BODY = "garbage [[[ not a tscn\n"
MAIN_SCENE = "res://main.tscn"
# C2 组用来踩 fs.write 覆盖确认门的临时文件（收尾会删）。
WRITE_SCRATCH = "res://_m4_cf.txt"

HINT_WRITE = ("这套测试要改文件、要读日志：引擎用写档启动"
              "（run_engine.py --tests m4 会自动带 --agent-write）。")


def open_full_session(host, port, timeout=20.0):
    """握手时**省掉** requested_capabilities，拿启动档全集。

    申请子集只会更少，而 m4 同时要用 fs.write（写坏场景）与 resource.write
    （重新导入），逐个列出容易漏。省掉这个键才是"我要这台引擎给我的全部"。
    """
    ws = WSClient(host, port, timeout=timeout)
    ws.connect()
    rpc = JsonRpcClient(ws, default_timeout_ms=30000)
    hello = rpc.call("agent.hello", {
        "protocol_version": str(PROTOCOL_VERSION),
        "client": {"name": "dsh-m4-tests", "version": "0.1.0"},
        "token": "dev",
    })
    return ws, rpc, hello


# ---------------------------------------------------------------------------
# 收事件：把通知从两个入口一起收
# ---------------------------------------------------------------------------


class Pump:
    """事件收集器。

    通知有**两个入口**，漏一个就会得到"事件一条都没来"的假象：
    1. 自己读原始帧时看到的（下面 _read_frames）；
    2. ``rpc.call()`` 等响应期间顺手读到的——它们被塞进 ``rpc.notifications``，
       不会回到我们的读帧循环里（ws_client.py 的 _read_until 就是这么写的）。
    每次 pump 先把第 2 路抽干，再读第 1 路。
    """

    def __init__(self, rpc):
        self.rpc = rpc
        self.events = []
        self.responses = []
        self.closed = False
        self.close_reason = ""

    def _absorb_pending(self):
        while self.rpc.notifications:
            self.events.append(self.rpc.notifications.pop(0))

    def _read_frames(self, deadline, stop):
        while not stop():
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                return
            self.rpc.ws.set_timeout(max(0.05, remaining))
            try:
                opcode, payload = self.rpc.ws.recv_message()
            except socket.timeout:
                return
            except ConnectionClosed as e:
                self.closed = True
                self.close_reason = str(e)
                return
            if opcode == OP_BINARY:
                continue  # 二进制旁路不带事件
            text = payload.decode("utf-8")
            self.rpc.raw_messages.append(text)
            try:
                msg = json.loads(text)
            except ValueError:
                continue
            items = msg if isinstance(msg, list) else [msg]
            for item in items:
                if not isinstance(item, dict):
                    continue
                if item.get("id") is not None:
                    # 我们没在等它（例如别人先前留下的响应），留着别丢
                    self.responses.append(item)
                    continue
                self.events.append(item)

    def collect(self, seconds, until=None):
        """收通知直到 until(events) 为真或超时。返回 (本次新增的事件, 是否满足)。"""
        start = len(self.events)
        deadline = time.monotonic() + seconds
        self._absorb_pending()

        def stop():
            return until is not None and until(self.events)

        self._read_frames(deadline, stop)
        self._absorb_pending()
        return self.events[start:], bool(until and stop())

    def of(self, name, since=0):
        return [e for e in self.events[since:]
                if e.get("method") == name]


def _params(ev):
    p = ev.get("params")
    return p if isinstance(p, dict) else {}


def _wait_for(pump, names, seconds, match=None):
    """等到 names 里每一条都至少来一个（只看这次调用之后到的事件）。

    早先的写法在 ``until`` 里扫**全部**已收事件，于是同一个套件里第二组任务
    一开始就"条件已满足"（上一组的 task.progress 还在列表里），collect 立刻
    返回空列表——表现为"任务跑完了却收不到事件"。所以这里必须自己记起点。
    ``match`` 用来进一步限定（例如只要某个 task_id 的事件）。
    """
    want = set(names)
    start = len(pump.events)

    def until(events):
        have = {e.get("method") for e in events[start:]
                if match is None or match(_params(e))}
        return want.issubset(have)

    return pump.collect(seconds, until=until)


# ---------------------------------------------------------------------------
# 前置：订阅
# ---------------------------------------------------------------------------


def _preamble(ctx, c, ui, hello):
    granted = hello.get("capabilities") or []
    ctx.granted = granted
    for cap in ("fs.write", "resource.write", "engine.read"):
        c.ok(cap in granted, f"启动档里有 {cap}（写档 + 读日志都靠它）",
             "含该能力位", sorted(granted), HINT_WRITE)

    res = ui.rpc.call("agent.subscribe", {
        "events": list(EVENTS),
        "min_interval_ms": 0,
    })
    ctx.sub = res
    subscribed = res.get("subscribed") or []
    unavailable = res.get("unavailable") or []

    c.eq(sorted(subscribed), sorted(EVENTS), "A1 9 条事件全部订阅成功")
    c.eq(unavailable, [], "A2 unavailable 为空（9 条事件都有采集源）")
    ctx.subscribed = subscribed


# ---------------------------------------------------------------------------
# B 组：engine.ready（只发一次，机会留给第一个订阅者）
# ---------------------------------------------------------------------------


def _group_b(ctx, c, ui, pump):
    got, ok = _wait_for(pump, ["engine.ready"], 6.0)
    ready = [e for e in got if e.get("method") == "engine.ready"]
    c.ok(ok, "B1 订阅后收到 engine.ready", ">=1 条", len(ready),
         "如果一条都没来：引擎可能在你订阅之前就把 once 标志置了（那是 bug，"
         "应等第一个订阅者）")

    if not ready:
        return
    ev = ready[0]
    p = _params(ev)
    c.ok(p.get("version"), "B2 带 version 字段", "非空", p.get("version"))
    c.eq(p.get("mode"), "editor", "B3 mode = editor（specs 字段提到顶层）")
    c.ok(isinstance(p.get("port"), int) and p["port"] > 0,
         "B4 port 是正整数", ">0", p.get("port"))
    info = p.get("info")
    c.ok(isinstance(info, dict), "B5 顶层 info 原样带上", "dict", type(info).__name__)
    if isinstance(info, dict):
        c.eq(info.get("mode"), p.get("mode"), "B6 info.mode 与顶层一致")
        c.eq(info.get("port"), p.get("port"), "B7 info.port 与顶层一致")

    got2, _ = _wait_for(pump, [], 1.5)
    again = [e for e in got2 if e.get("method") == "engine.ready"]
    c.eq(len(again), 0, "B8 engine.ready 只发一次")


# ---------------------------------------------------------------------------
# C 组：log（空文本 = vformat 旧 bug；å·¥ = Latin-1 旧 bug）
# ---------------------------------------------------------------------------


def _group_c(ctx, c, ui, pump):
    base = len(pump.events)

    res = ui.call("fs.write", {"path": BAD_SCENE, "content": BAD_SCENE_BODY})
    c.ok(res.ok, "C1 把坏场景写进项目", "ok", res.message)

    res = ui.call("editor.scene.open", {"path": BAD_SCENE})
    # 打不开是**预期**（内容就是坏的）；这里只要求它别把连接弄挂。
    ctx.bad_open = res

    # 坏场景是**异步**解析的：open 返回时资源加载器可能还没走完，解析错误
    # 要等它真正去 load 才打出来。所以这里宁可等久一点（实测通常 1 秒内到，
    # 机器忙的时候会拖到几秒）。
    got, ok = _wait_for(pump, ["log"], 20.0)
    logs = [e for e in got if e.get("method") == "log"]
    c.ok(ok and bool(logs), "C2 引擎打日志时收到 log 事件", ">=1 条", len(logs),
         "一条都没来：AgentLogger 没装上，或 sink 没接上")

    if not logs:
        return

    shaped = [_params(e) for e in logs]
    bad_keys = [p for p in shaped
                if not isinstance(p.get("level"), str)
                or not isinstance(p.get("source"), str)
                or not isinstance(p.get("text"), str)]
    c.eq(len(bad_keys), 0, "C3 每条 log 都带 level/source/text 三个字符串")

    empty = [p for p in shaped if p.get("text", "") == ""]
    c.eq(len(empty), 0, "C4 没有空 text（vformat 把 va_list 当实参时全空）")

    mojibake = [p for p in shaped
                if "å·" in p.get("text", "") or "ï¼" in p.get("text", "")]
    c.eq(len(mojibake), 0, "C5 没有 Latin-1 乱码（中文字面量要走 String::utf8）",
         f"乱码样例：{mojibake[0].get('text', '')[:60]}" if mojibake else "")

    levels = {p.get("level") for p in shaped}
    c.ok(levels.issubset({"debug", "info", "warning", "error"}),
         "C6 level 取值在 spec 范围内", "debug/info/warning/error", sorted(levels))

    ctx.log_count = len(logs)


# ---------------------------------------------------------------------------
# C2 组：fs.write 覆盖已存在文件必须走 dispatcher 确认门
# ---------------------------------------------------------------------------


def _group_c2_write_confirm(ctx, c, ui, pump):
    """C2：覆盖写 → -32012 + token → 带票重发 ok。

    回归防线：修复前 fs.write 自造"只要 args 里有 confirm 就放行"的判断，而
    dispatcher 会把 args.confirm 摘掉，于是它永远回 -32012 且不给 confirm_request，
    被判成 -32603，覆盖写**永远走不通**。C 组只写新文件抓不到它，这里专门覆盖一次。
    """
    res = ui.call("fs.write", {"path": WRITE_SCRATCH, "content": "v1"})
    if not c.ok(res.ok, "C2-1 新建临时文件成功", "ok", res.message):
        return

    res = ui.call("fs.write", {"path": WRITE_SCRATCH, "content": "v2"})
    c.ok(not res.ok and res.code == -32012, "C2-2 覆盖被拦 -32012（不是 -32603）",
         "-32012 confirmation_required", res.code,
         "docs/07 §6：工具回 -32012 必须给 confirm_request，否则判 -32603")
    token = res.data.get("confirm_token") or ""
    c.ok(bool(token), "C2-3 dispatcher 签发 confirm_token", "非空", token[:12] + "...",
         "docs/07 §6：令牌由 dispatcher 签发，工具不自造")
    c.ok(bool(res.data.get("confirm_request")), "C2-4 给了人读的 confirm_request",
         "非空", str(res.data.get("confirm_request"))[:60], "docs/07 §6")

    res = ui.call("fs.write", {"path": WRITE_SCRATCH, "content": "v2"}, confirm=token)
    c.ok(res.ok, "C2-5 带 params.confirm 重发 → 执行成功", "ok", res.message,
         "docs/07 §6：token 放 tools.call 的 params.confirm")

    res = ui.call("fs.read", {"path": WRITE_SCRATCH})
    c.ok(res.ok and res.get("content") == "v2", "C2-6 文件内容确为 v2", "v2",
         res.get("content"), "specs/tools/resource.toml fs.read")

    res = ui.call("fs.write", {"path": WRITE_SCRATCH, "content": "v9"}, dry_run=True)
    c.ok(res.ok and res.dry_run, "C2-7 dry_run 覆盖不触发确认门", "ok dry_run",
         res.message, "docs/07 §6：dry_run 不拦")

    res = ui.call("fs.write", {"path": WRITE_SCRATCH, "content": "v2"}, confirm=token)
    c.ok(not res.ok and res.code == -32012 and res.data.get("reason") == "unknown",
         "C2-8 复用已消耗票 → unknown", "-32012 reason=unknown",
         f"code={res.code} reason={res.data.get('reason')}",
         "docs/07 §6：token 一次性消耗")


# ---------------------------------------------------------------------------
# D 组：task.progress / task.finished（队列真的在推）
# ---------------------------------------------------------------------------


def _group_d(ctx, c, ui, pump):
    base = len(pump.events)

    res = ui.call("resource.reimport", {"paths": [MAIN_SCENE], "async": True})
    c.ok(res.ok, "D1 async=true 立刻受理（不阻塞）", "ok",
         f"[{res.code}] {res.message}" if not res.ok else res.get("queued"))
    if not res.ok:
        return

    task_id = res.get("task_id")
    c.ok(isinstance(task_id, str) and task_id, "D2 回包带 task_id", "非空 string", task_id)
    c.eq(res.get("queued"), True, "D3 queued = true")
    c.eq(res.get("count"), 1, "D4 count 是被受理的文件数")
    c.ok(isinstance(res.get("chunks"), int) and res.get("chunks") >= 1,
         "D5 chunks >= 1（分片数）", ">=1", res.get("chunks"))
    if not isinstance(task_id, str) or not task_id:
        return
    ctx.task_id = task_id

    got, ok = _wait_for(pump, ["task.progress", "task.finished"], 10.0,
                       match=lambda p: p.get("id") == task_id)
    mine = [e for e in got
            if e.get("method") in ("task.progress", "task.finished")
            and _params(e).get("id") == task_id]
    c.ok(ok and bool(mine), "D6 收到本任务的事件", ">=1 条", len(mine),
         "一条都没来：队列没 tick，或 hub 没把事件投出去")

    if not mine:
        return

    prog = [_params(e) for e in mine if e.get("method") == "task.progress"]
    fin = [_params(e) for e in mine if e.get("method") == "task.finished"]

    c.ok(bool(prog), "D7 至少一条 task.progress", ">=1", len(prog))
    c.ok(bool(fin), "D8 有一条 task.finished", "1 条", len(fin), "任务跑完却没有结束事件")
    if not prog or not fin:
        return

    c.eq(prog[0].get("done"), 0, "D9 第一条 progress 的 done = 0（受理即报）")
    dones = [p.get("done") for p in prog]
    c.eq(dones, sorted(dones), "D10 done 单调不减", dones)
    totals = {p.get("total") for p in prog}
    c.eq(totals, {res.get("count")}, "D11 total 与回包的 count 一致")
    c.eq({p.get("phase") for p in prog if p.get("phase")}, {"resource.reimport"},
         "D12 phase 是任务类型名")

    f = fin[0]
    c.eq(f.get("ok"), True, "D13 任务成功结束（ok=true）")
    c.ok(isinstance(f.get("ms"), (int, float)) and f.get("ms") >= 0,
         "D14 带耗时 ms", ">=0", f.get("ms"))
    c.eq(f.get("error"), None, "D15 成功时没有 error 字段（不是空串）")
    c.eq(len(fin), 1, "D16 一个任务只发一次 finished")


def _group_d2(ctx, c, ui, pump):
    """resource.reimport_all：TaskQueue 的第二个生产者。

    与 D 组的区别在于**谁去找文件**：resource.reimport 要调用方先把路径凑齐，
    reimport_all 自己走资源树。所以这里先造一个真能被导入的资源（SVG 是纯
    文本，fs.write 写得进去），否则工程里一个可导入文件都没有，count 会一直是
    0，测出来的只是"空工程也能返回"。
    """
    # 等首帧扫描把夹具里的 icon.svg 登记进来（新工程第一次扫可能要几百毫秒）。
    preview = []
    for _ in range(20):
        probe = ui.call("resource.reimport_all", {}, dry_run=True)
        preview = (probe.get("would_reimport") or []) if probe.ok else []
        if ICON_SVG in preview:
            break
        time.sleep(0.5)
    c.ok(ICON_SVG in preview,
         "D2-2 资源树里收得到夹具里那个可导入资源", ICON_SVG, preview[:5],
         "没收到：文件系统没扫到 icon.svg，或它对 get_importer_by_file 不认为是可导入")

    probe = ui.call("resource.reimport_all", {}, dry_run=True)
    c.eq(probe.get("dry_run"), None, "D2-3 dry_run 回包里不出现 task_id 之外的排队字段")
    c.ok(isinstance(probe.get("would_reimport"), list),
         "D2-4 dry_run 给出 would_reimport 预览", "list", type(probe.get("would_reimport")).__name__)
    c.ok(ICON_SVG in (probe.get("would_reimport") or []),
         "D2-5 预览里含夹具里那个可导入资源（get_importer_by_file 判据成立）", ICON_SVG,
         (probe.get("would_reimport") or [])[:5])
    # 反面证据：不需要导入的文件不该被收进来。空工程里 .tscn/.log 曾经被算进去。
    c.ok(MAIN_SCENE not in (probe.get("would_reimport") or []),
         "D2-5b 不需要导入的 .tscn 不在预览里", f"排除 {MAIN_SCENE}",
         (probe.get("would_reimport") or [])[:5])

    base = len(pump.events)
    res = ui.call("resource.reimport_all", {})
    c.ok(res.ok, "D2-6 真跑一次立刻受理（不阻塞）", "ok",
         f"[{res.code}] {res.message}" if not res.ok else res.get("queued"))
    if not res.ok:
        return
    task_id = res.get("task_id")
    c.ok(isinstance(task_id, str) and task_id, "D2-7 回包带 task_id", "非空 string", task_id)
    c.eq(res.get("queued"), True, "D2-8 queued = true")

    got, ok = _wait_for(pump, ["task.progress", "task.finished"], 15.0,
                        match=lambda p: p.get("id") == task_id)
    mine = [e for e in got
            if e.get("method") in ("task.progress", "task.finished")
            and _params(e).get("id") == task_id]
    c.ok(ok and bool(mine), "D2-9 收到本任务的事件", ">=1 条", len(mine))
    if not mine:
        return

    prog = [_params(e) for e in mine if e.get("method") == "task.progress"]
    fin = [_params(e) for e in mine if e.get("method") == "task.finished"]
    c.ok(bool(prog), "D2-10 至少一条 task.progress", ">=1", len(prog))
    c.eq({p.get("phase") for p in prog if p.get("phase")}, {"resource.reimport_all"},
         "D2-11 phase 是任务类型名（与 reimport 区分开）")
    c.ok(bool(fin) and fin[0].get("ok") is True,
         "D2-12 任务成功结束", True, fin[0] if fin else None)

    # limit 的边界
    bad = ui.call("resource.reimport_all", {"limit": 0})
    c.ok(not bad.ok and bad.code == -32602,
         "D2-13 limit=0 → invalid_params", -32602,
         f"ok={bad.ok} code={bad.code}")


# ---------------------------------------------------------------------------
# E 组：订阅本身的边界
# ---------------------------------------------------------------------------


def _group_e(ctx, c, ui, pump):
    # 不认识的名字**不**让整条请求失败：一个拼错的元素不该把另外 8 个正确名字一起作废，
    # 所以它进 ignored。客户端据此能立刻发现自己拼错了，而不是等超时。
    res = ui.rpc.call("agent.subscribe", {"events": ["no.such.event"]})
    c.eq(res.get("subscribed"), [], "E1 不认识的事件名不进 subscribed")
    c.eq(res.get("ignored"), ["no.such.event"], "E2 它进 ignored（不是静默丢掉）")

    ok, payload = ui.rpc.try_call("agent.subscribe", {"events": None})
    c.ok(not ok, "E3 events 缺失/为 null 被拒（这是硬错误）", "错误",
         payload.message if not ok else payload)
    if not ok:
        c.eq(payload.code, E_INVALID_PARAMS, "E4 该错误码是 -32602")
        c.eq((payload.data or {}).get("param"), "events", "E5 回包点名 events 参数")

    # 空列表是合法的"什么都不订阅"：幂等，不是错误
    res = ui.rpc.call("agent.subscribe", {"events": []})
    c.eq(res.get("subscribed"), [], "E6 订阅空列表成功且为空")

    res = ui.rpc.call("agent.unsubscribe", {"events": ["scene.changed"]})
    c.eq(res.get("subscribed"), ["scene.changed"],
         "E7 退订回的是「从现在起不再订阅」的那些名字")

    res = ui.rpc.call("agent.subscribe", {"events": ["task.progress"]})
    c.ok("task.progress" in (res.get("subscribed") or []),
         "E8 退订一条不影响其它事件，且能重新订阅", "含 task.progress",
         res.get("subscribed"))
    c.eq(res.get("unavailable"), [], "E9 重新订阅后 task.progress 有源")


# ---------------------------------------------------------------------------
# G 组：二进制旁路（docs/05 §8）
# ---------------------------------------------------------------------------


def _group_binary(rpc, c):
    """blob=true：超过 64 KiB 的 base64 被替换成 __bin__，实体走二进制帧。

    用 fs.read 读一个 80 KB 的确定性夹具，比截图更适合 headless：
    它不依赖渲染，却能完整验证"JSON 先到、二进制后到、按 stream_id 拼回"。
    """
    big = "res://binary_probe.bin"
    res = rpc.call("tools.call", {
        "name": "fs.read",
        "args": {"path": big, "max_bytes": 200000},
        "blob": True,
    })
    result = res.get("result") or {}
    c.eq(result.get("bytes"), 80000, "B1 大文件字节数正确")
    c.ok(isinstance(result.get("__bin__"), int), "B2 大载荷回 __bin__ 流 id",
         "int", result.get("__bin__"))
    c.ok("content" not in result, "B3 blob=true 时 base64 被移除",
         "无 content", sorted(result.keys()))
    sid = result.get("__bin__")
    data = rpc.read_binary(sid, timeout=20.0)
    c.eq(len(data), 80000, "B4 二进制帧拼回 80000 字节")
    c.eq(data[:4], bytes([11, 48, 85, 122]), "B5 首 4 字节与夹具公式一致")
    c.ok(data == bytes((i * 37 + 11) % 256 for i in range(80000)),
         "B6 全部字节逐一对上（不是只拼了个长度）", "完全一致", f"{len(data)} 字节")

    res = rpc.call("tools.call", {
        "name": "fs.read",
        "args": {"path": big, "max_bytes": 200000},
    })
    old = res.get("result") or {}
    c.ok(isinstance(old.get("content"), str) and "__bin__" not in old,
         "B7 不带 blob 时仍走旧 base64 路径（无 __bin__）",
         "content=str / 无 __bin__", sorted(old.keys()))

    small = rpc.call("tools.call", {
        "name": "fs.read",
        "args": {"path": "res://icon.svg"},
        "blob": True,
    })
    small_result = small.get("result") or {}
    c.ok("content" in small_result and "__bin__" not in small_result,
         "B8 小于阈值的载荷即使 blob=true 也留在 base64",
         "content 在 / __bin__ 不在", sorted(small_result.keys()))


# ---------------------------------------------------------------------------
# F 组：engine.shutting_down（唯一一条只能在进程结束时发的）
# ---------------------------------------------------------------------------


def _free_port():
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def _wait_port(port, proc, timeout):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if proc.poll() is not None:
            return False
        try:
            with socket.create_connection(("127.0.0.1", port), timeout=0.5):
                return True
        except OSError:
            time.sleep(0.1)
    return False


def _group_f(ctx, c, ui, pump):
    """engine.shutting_down 只能在引擎**自己正常退出**时发。

    所以这一组不碰当前这台引擎（它还要给别的套件用，而且"退出"这种事
    一旦发生就不可逆），而是**另起一台一次性引擎**：临时工程目录 + 自己的
    端口 + --quit-after，让它到点自己退。taskkill 走不到析构，测不出这条事件，
    而这正是历史上"事件流缺口"最难验的一条。
    """
    exe = os.environ.get("DSH_ENGINE_EXE", "")
    if not exe or not Path(exe).is_file():
        c.warn("F1 拿不到引擎路径，跳过 shutting_down",
               "run_engine.py 会通过 DSH_ENGINE_EXE 传进来；单独跑时自己设这个变量")
        return

    import shutil
    import subprocess
    import tempfile

    fixtures = Path(__file__).resolve().parent.parent / "fixtures"
    tmp = Path(tempfile.mkdtemp(prefix="m4-shutdown-"))
    port = _free_port()
    log_path = tmp / "engine.log"
    proc = None
    try:
        # 复制一份干净工程：不能直接用 fixtures，第一台引擎正开着它，
        # 两个编辑器同时开同一个工程会互相改 .godot/ 缓存。
        for name in ("project.godot", "main.tscn"):
            shutil.copy2(fixtures / name, tmp / name)

        cmd = [exe, "--headless", "--editor", "--path", str(tmp),
               str(tmp / "main.tscn"),
               "--agent-port", str(port), "--agent-token", "dev",
               # 到点自己退 = 走 AgentHost 析构 = 发 engine.shutting_down。
               # 3000 帧在 headless 下约 20s（帧率被 low_processor_mode 限到 ~145fps），
               # 600 帧只有 4s，起完引擎就没时间订阅了。
               "--quit-after", "3000"]
        with open(log_path, "wb") as log_file:
            proc = subprocess.Popen(cmd, stdout=log_file, stderr=subprocess.STDOUT,
                                    cwd=str(tmp))

        if not _wait_port(port, proc, 40.0):
            tail = ""
            if log_path.is_file():
                tail = log_path.read_text(encoding="utf-8", errors="replace")[-500:]
            c.ok(False, "F2 一次性引擎起得来", "端口就绪", f"没等到端口；日志尾部：{tail}")
            return

        ws2 = WSClient("127.0.0.1", port, timeout=20.0)
        ws2.connect()
        rpc2 = JsonRpcClient(ws2, default_timeout_ms=30000)
        try:
            rpc2.call("agent.hello", {
                "protocol_version": str(PROTOCOL_VERSION),
                "client": {"name": "dsh-m4-shutdown", "version": "0.1.0"},
                "token": "dev",
            })
            sub = rpc2.call("agent.subscribe", {"events": ["engine.shutting_down"]})
            c.eq(sub.get("subscribed"), ["engine.shutting_down"],
                 "F3 订阅 shutting_down 成功")
            c.eq(sub.get("unavailable"), [],
                 "F4 它有采集源（以前的实现会报 unavailable）")

            p2 = Pump(rpc2)
            got, ok = p2.collect(60.0, until=lambda evs: any(
                e.get("method") == "engine.shutting_down" for e in evs))
            down = [e for e in got if e.get("method") == "engine.shutting_down"]
            c.ok(ok and bool(down), "F5 引擎正常退出时发出 engine.shutting_down",
                 ">=1 条", len(down),
                 "一条都没来：要么走的是 taskkill（不走析构），要么 notify 没接进析构")
            if down:
                c.eq(_params(down[0]).get("reason"), "engine_exit",
                     "F6 reason = engine_exit")

            deadline = time.monotonic() + 15.0
            while not p2.closed and time.monotonic() < deadline:
                p2.collect(1.0)
            c.ok(p2.closed, "F7 退出后连接被关闭", "已关闭",
                 p2.close_reason or "仍在连接", "引擎退出却不关连接，客户端会一直等")
        finally:
            try:
                ws2.close()
            except Exception:  # noqa: BLE001
                pass

        rc = proc.wait(timeout=30)
        c.eq(rc, 0, "F8 一次性引擎的退出码是 0（正常退出，不是被杀）")
    finally:
        if proc is not None and proc.poll() is None:
            proc.kill()
            try:
                proc.wait(timeout=10)
            except subprocess.TimeoutExpired:
                pass
        shutil.rmtree(tmp, ignore_errors=True)


# ---------------------------------------------------------------------------
# 入口
# ---------------------------------------------------------------------------


GROUPS = [
    ("B engine.ready", _group_b),
    ("C log", _group_c),
    ("C2 fs.write 覆盖确认门", _group_c2_write_confirm),
    ("D task.*", _group_d),
    ("D2 resource.reimport_all", _group_d2),
    ("E 订阅边界", _group_e),
    ("G 二进制旁路", lambda ctx, c, ui, pump: _group_binary(ui.rpc, c)),
    ("F engine.shutting_down", _group_f),
]


class Ctx:
    pass


def run_against_engine(host, port):
    c = Checker("M4 事件流", real=True)
    try:
        ws, rpc, hello = open_full_session(host, port)
    except Exception as e:  # noqa: BLE001
        c.ok(False, "连接并完成 agent.hello", "握手成功",
             f"{type(e).__name__}: {e}", HINT_WRITE)
        return c.summary()

    ui = UiSession(rpc)
    pump = Pump(rpc)
    ctx = Ctx()

    def group(title, fn):
        if pump.closed:
            c.warn(f"{title}：跳过", "前面的组已经把引擎退掉了")
            return
        print(f"\n-- {title} --")
        try:
            fn(ctx, c, ui, pump)
        except Exception as e:  # noqa: BLE001 —— 单组崩溃记一条失败，不拖垮其余组
            c.ok(False, f"{title}：未抛异常", "正常返回", f"{type(e).__name__}: {e}")

    try:
        _preamble(ctx, c, ui, hello)
        for title, fn in GROUPS:
            group(title, fn)
    finally:
        # 坏场景是我们写进去的，必须自己删：留着会让下一次跑 C1 撞"文件已存在"
        # （而且 .gitignore 之外多一个文件，check-layout 也会报未登记）。
        fixtures = Path(__file__).resolve().parent.parent / "fixtures"
        for name in ("_m4_bad.tscn", "_m4_cf.txt"):
            try:
                (fixtures / name).unlink()
            except OSError:
                pass
        try:
            ws.close()
        except Exception:  # noqa: BLE001
            pass
    return c.summary()


def run_self_test():
    """不连引擎的自检：常量自洽 + 本文件的收事件逻辑不依赖引擎。"""
    c = Checker("M4 自检", real=False)
    c.eq(len(EVENTS), 9, "事件表是 9 条（specs/protocol.toml 的 [[event]] 全表）")
    c.eq(len(set(EVENTS)), 9, "事件表无重复")
    c.ok("task.progress" in EVENTS and "task.finished" in EVENTS,
         "task.* 在表里（M4 的缺口就是这两条）", "含 task.*", "yes")
    c.ok("engine.shutting_down" in EVENTS,
         "shutting_down 在表里（只能靠正常退出触发）", "含该条", "yes")
    c.ok(BAD_SCENE.startswith("res://") and BAD_SCENE.endswith(".tscn"),
         "坏场景是 res:// 下的 .tscn（才能被 scene.open 认）", "res://*.tscn", BAD_SCENE)
    c.ok("[[[" in BAD_SCENE_BODY, "坏场景内容确实是坏语法", "解析必失败", BAD_SCENE_BODY.strip())
    c.ok(PROTOCOL_VERSION >= 1, "协议版本可读", ">=1", PROTOCOL_VERSION)

    # Pump 的两路合并：不给引擎，纯用假数据验证"从 notifications 抽干"这一路
    class _FakeRpc:
        def __init__(self):
            self.notifications = [{"method": "log", "params": {"text": "x"}}]

    p = Pump(_FakeRpc())
    p.collect(0.0)
    c.eq([e.get("method") for e in p.events], ["log"],
         "Pump 会从 rpc.notifications 抽干（否则会误判「事件一条都没来」）")

    # 二进制旁路聚合（docs/05 §8）：头是 u8 + u64 + u32 + u32，大端。
    rpc = JsonRpcClient(None)
    body = b"binary-probe" * 3
    sid = 9
    head = struct.pack("!BQII", 0x01, sid, len(body), 0) + body[:10]
    tail = struct.pack("!BQII", 0x03, sid, len(body), 10) + body[10:]
    rpc._ingest_binary(head)
    rpc._ingest_binary(tail)
    c.eq(rpc.read_binary(sid, timeout=0.01), body,
         "二进制流按 stream_id 拼回原始字节（blob_start/chunk/end）")
    return c.summary()


def main(argv=None):
    parser = argparse.ArgumentParser(description="M4 事件流集成测试")
    parser.add_argument("--self-test", action="store_true",
                        help="不连引擎，只验证本文件常量与收事件逻辑")
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=4141)
    args = parser.parse_args(argv)

    if args.self_test:
        return run_self_test()
    return run_against_engine(args.host, args.port)


if __name__ == "__main__":
    sys.exit(main())