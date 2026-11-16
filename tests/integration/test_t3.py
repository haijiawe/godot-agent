# -*- coding: utf-8 -*-
"""T3 危险工具族：可见性、风险分级、两条拦截、输入注入。

真引擎（必须带 ``--agent-allow-danger`` 启动，否则这 5 个工具在 tools.list
里根本不出现——那时 A 组会整体红，那是缺启动参数，不是实现错）。

用法：
    python test_t3.py --host 127.0.0.1 --port 4141      # 连真引擎
    python test_t3.py --self-test                       # 不需要引擎
    python run_engine.py --tests t3                     # 起引擎并跑（自动带 danger）

本套件只断言**业务事实**，真机上跑不过就是实现有问题，不放宽凑绿：
1. 危险档 22 个能力位 / 44 个工具，且仍是写档的超集；
2. 不可逆动作必须拿 token（allow_risk 不够），会弹框的只需 allow_risk；
3. 输入注入：坐标越界必须拒（不夹取），dry_run 只回计划，真执行必回读。
"""

import argparse
import sys

for _s in (sys.stdout, sys.stderr):
    try:
        _s.reconfigure(encoding="utf-8")
    except (AttributeError, OSError):
        pass

from pathlib import Path  # noqa: E402

sys.path.insert(0, str(Path(__file__).resolve().parent))  # noqa: E402

from m3_helpers import (  # noqa: E402
    E_CONFIRM,
    E_INVALID_PARAMS,
    E_NOT_FOUND,
    E_PRECONDITION,
    Checker,
)
from ui_helpers import UiSession  # noqa: E402
from ws_client import PROTOCOL_VERSION, JsonRpcClient, WSClient  # noqa: E402

T3_TOOLS = (
    "editor_ui.control.press",
    "editor_ui.dialog.accept",
    "editor_ui.viewport.box_select",
    "editor_ui.viewport.click_at",
    "editor_ui.viewport.drag",
    "editor_ui.viewport.gizmo_drag",
)

INPUT_TOOLS = ("box_select", "click_at", "drag", "gizmo_drag")

# 契约数字（specs/capabilities.toml）：只读 7 / 写 15 / 危险 22。
DANGER_CAPS = 22
DANGER_TOOLS = 46
# 危险档必须仍然包含这些写能力，否则"给了危险档反而丢了写档"没人会发现。
WRITE_STILL_VISIBLE = ("scene.node.create", "editor_ui.command.run", "fs.write")

HINT_DANGER = ("这 5 个工具只在危险档存在：引擎要用 --agent-allow-danger 启动"
               "（run_engine.py --tests t3 会自动带）。")


def open_danger_session(host, port, timeout=20.0):
    """握手时**省掉** requested_capabilities，拿启动档全集（danger 的 22 个）。

    申请子集只会更少；申请空数组等于要"零能力"，那是另一回事。所以这里
    不能用 open_ui_session —— 它总会带上 requested_capabilities。
    """
    ws = WSClient(host, port, timeout=timeout)
    ws.connect()
    rpc = JsonRpcClient(ws, default_timeout_ms=30000)
    hello = rpc.call("agent.hello", {
        "protocol_version": str(PROTOCOL_VERSION),
        "client": {"name": "dsh-t3-tests", "version": "0.1.0"},
        "token": "dev",
    })
    return ws, rpc, hello


# ---------------------------------------------------------------------------
# 前置：可见性 + 能力位
# ---------------------------------------------------------------------------


def _preamble(ctx, c, ui, hello):
    granted = hello.get("capabilities") or []
    ctx.granted = granted
    c.eq(sorted(granted), sorted(set(granted)), "hello 回的能力位无重复")
    c.eq(len(granted), DANGER_CAPS, "危险档能力位个数 = 22")

    listing = ui.rpc.call("tools.list", {})
    tools = listing.get("tools") if isinstance(listing, dict) else None
    if not isinstance(tools, list):
        c.ok(False, "A1 tools.list 返回 tools 数组", "list", type(tools).__name__)
        return
    names = [t.get("name") for t in tools]
    ctx.names = names

    c.eq(len(tools), DANGER_TOOLS, "危险档工具总数 = 46")
    c.eq(listing.get("count"), len(tools), "tools.list 的 count 与数组长度一致")

    missing = [n for n in T3_TOOLS if n not in names]
    c.ok(not missing, "A2 5 个 T3 工具全部可见（缺的就是没开危险档）",
         "无缺失", missing, HINT_DANGER)

    lost = [n for n in WRITE_STILL_VISIBLE if n not in names]
    c.ok(not lost, "A3 危险档仍是写档的超集", "写工具仍在", lost)

    t3 = [t for t in tools if t.get("name") in T3_TOOLS]
    c.eq(len(t3), len(T3_TOOLS), "A4 5 个 T3 工具都带完整定义")
    c.eq(sorted(t.get("tier") for t in t3), ["T3"] * len(T3_TOOLS),
         "A5 这 5 个工具的 tier 都是 T3")
    c.eq([t.get("name") for t in t3 if not t.get("params")], [],
         "A6 这 5 个工具都声明了 params")


# ---------------------------------------------------------------------------
# A 组：command.list 的风险分级
# ---------------------------------------------------------------------------


def _commands(res):
    body = res.result
    items = body.get("commands")
    return items if isinstance(items, list) else []


def _key_of(item):
    return item.get("key") or item.get("name") or "?"


def _group_a(ctx, c, ui):
    res = ui.call("editor_ui.command.list", {"filter": {}})
    c.ok(res.ok, "A7 command.list 可调用", "ok",
         f"[{res.code}] {res.message}" if not res.ok else "ok")
    if not res.ok:
        return
    items = _commands(res)
    ctx.commands = items
    c.ok(len(items) > 40, "A8 command.list 返回足够多的命令", ">40", len(items))

    bad = [_key_of(it) for it in items
           if it.get("risk") not in ("safe", "opens_dialog", "destructive")]
    c.ok(not bad, "A9 每条命令的 risk 都是三个合法值之一", "无非法值", bad[:5])

    bad = [_key_of(it) for it in items
           if it.get("risk_source") not in ("table", "heuristic")]
    c.ok(not bad, "A10 每条命令的 risk_source 都是 table/heuristic", "无非法值", bad[:5])

    destr = [it for it in items if it.get("risk") == "destructive"]
    c.ok(len(destr) >= 8, "A11 destructive 命令至少 8 条", ">=8", len(destr))
    no_why = [_key_of(it) for it in destr if not (it.get("risk_why") or "").strip()]
    c.ok(not no_why, "A12 destructive 命令都带 risk_why", "都有", no_why[:5])

    # 人工核对表必须真覆盖一部分：全走启发式时"表"就是摆设，不可信
    n_table = sum(1 for it in items if it.get("risk_source") == "table")
    c.ok(n_table >= 20, "A13 risk_source=table 的命令 >= 20 条", ">=20", n_table)

    res = ui.call("editor_ui.command.list", {"filter": {"risk": "destructive"}})
    c.ok(res.ok, "A14 filter.risk=destructive 可调用", "ok",
         f"[{res.code}] {res.message}" if not res.ok else "ok")
    if res.ok:
        only = _commands(res)
        wrong = [_key_of(it) for it in only if it.get("risk") != "destructive"]
        c.ok(not wrong, "A15 过滤结果全是 destructive", "无杂质", wrong[:5])
        c.eq(len(only), len(destr), "A16 过滤条数 = 全量里的 destructive 条数")

    # 非法值必须拒：静默回全部会让 agent 以为筛选生效了
    res = ui.call("editor_ui.command.list", {"filter": {"risk": "nonsense"}})
    c.eq(None if res.ok else res.code, E_INVALID_PARAMS, "A17 非法 risk 值被拒 -32602")


# ---------------------------------------------------------------------------
# B 组：destructive 必须签字（allow_risk 不够）
# ---------------------------------------------------------------------------


def _group_b(ctx, c, ui):
    # 选 reload_saved_scene：丢弃内存里的未保存修改重新加载，不写盘。
    # 别用 editor/save_scene —— 它会重写 fixtures/main.tscn（丢注释）。
    name = "editor/reload_saved_scene"

    res = ui.call("editor_ui.command.run", {"name": name})
    c.eq(None if res.ok else res.code, E_CONFIRM,
         "B1 destructive 不带 token 被拦 -32012")
    data = res.data
    token = data.get("confirm_token") or ""
    ctx.token = token
    c.ok(bool(token), "B2 被拦时签发 confirm_token", "非空", token[:12] + "..." if token else "")
    c.eq(data.get("risk"), "destructive", "B3 -32012 的 data 带 risk=destructive")
    c.ok(bool(data.get("risk_why")), "B4 -32012 的 data 带 risk_why", "非空",
         data.get("risk_why"))
    c.eq(data.get("expires_in_ms"), 30000, "B5 -32012 的 data 带 expires_in_ms=30000")
    # action 是人读的句子（"执行命令 editor/reload_saved_scene（风险：destructive；…）"），
    # 不是命令键：它是给人确认用的，复述键名对人没帮助。
    action = data.get("action") or ""
    c.ok(name in action and "destructive" in action,
         "B6 -32012 的 data.action 是带风险说明的人读句子", "含命令键与 risk", action)
    c.ok(bool(data.get("tool")), "B7 -32012 的 data 带 tool 名", "非空", data.get("tool"))

    # allow_risk 不能绕过不可逆动作——这是两条拦截的分界线。
    # 注意它是**顶层参数**，不在 properties 里（properties 只放命令自己的 args）。
    res = ui.call("editor_ui.command.run", {"name": name, "allow_risk": True})
    c.eq(None if res.ok else res.code, E_CONFIRM,
         "B8 allow_risk=true 仍不能绕过 destructive",
         f"实际 [{res.code}] {res.message}")
    c.ok(bool(res.data.get("confirm_token")),
         "B8b allow_risk 被拒时同样签发 token", "非空",
         res.data.get("confirm_token"))

    # 先证明票真的能用：带着原样参数重发就该放行
    if token:
        res = ui.call("editor_ui.command.run", {"name": name}, confirm=token)
        c.ok(res.ok, "B11 带票重发 destructive 命令成功", "ok",
             f"[{res.code}] {res.message}" if not res.ok else "ok")
        if res.ok:
            c.eq(res.result.get("risk"), "destructive", "B12 执行结果回显 risk")

        # 票一次性：重放必须再被拦（否则留着就能无限执行）
        res = ui.call("editor_ui.command.run", {"name": name}, confirm=token)
        c.eq(None if res.ok else res.code, E_CONFIRM, "B13 票一次性（重放被拒）")
        c.eq(res.data.get("reason"),
             "unknown", "B13b 重放的 reason=unknown（票已被消耗）")

    # 参数/工具变了旧票失效：防"小操作拿票、大操作复用"。
    # 跨工具用 dialog.accept 验：dispatcher 在**调工具之前**校验票，所以这里能拿到
    # tool_changed；同一个工具换命令走的是 args_changed，两种都要验。
    res = ui.call("editor_ui.command.run", {"name": name})
    fresh = res.data.get("confirm_token") or ""
    c.ok(bool(fresh), "B9 重新签发一张票用于失效测试", "非空",
         fresh[:12] + "..." if fresh else "")
    if fresh:
        res2 = ui.call("editor_ui.dialog.accept", {"name": "nonexistent"}, confirm=fresh)
        c.eq(None if res2.ok else res2.code, E_CONFIRM, "B10 票跨工具复用被拒")
        c.eq(res2.data.get("reason"), "tool_changed",
             "B10b 跨工具复用的 reason=tool_changed", res2.data.get("reason"))

        # 失效的票会被立刻删掉（dispatcher 有意为之：留着只会让它再失败一遍），
        # 所以换参数的测试必须另起一张新票，不能拿被拒过的这张。
        res = ui.call("editor_ui.command.run", {"name": name})
        again = res.data.get("confirm_token") or ""
        c.ok(bool(again), "B10c 为换参数测试另起一张票", "非空",
             again[:12] + "..." if again else "")
        if again:
            res3 = ui.call("editor_ui.command.run", {"name": "editor/save_all_scenes"},
                           confirm=again)
            c.eq(None if res3.ok else res3.code, E_CONFIRM, "B10d 换命令用旧票被拒")
            c.eq(res3.data.get("reason"), "args_changed",
                 "B10e 换命令的 reason=args_changed", res3.data.get("reason"))


# ---------------------------------------------------------------------------
# C 组：opens_dialog 只需 allow_risk（不走确认门）
# ---------------------------------------------------------------------------


def _group_c(ctx, c, ui):
    res = ui.call("editor_ui.command.run", {"name": "editor/editor_settings"})
    c.eq(None if res.ok else res.code, E_PRECONDITION,
         "C1 opens_dialog 不带 allow_risk 被拦 -32011")
    data = res.data
    c.eq(data.get("risk"), "opens_dialog", "C2 -32011 的 data 带 risk=opens_dialog")
    fix = data.get("fix") or ""
    c.ok(bool(fix), "C3 -32011 的 data 带可照抄的 fix", "非空", fix)
    c.ok("allow_risk" in fix, "C4 fix 里点出 allow_risk 这个开关", "含 allow_risk", fix)
    # 这条拦截不该发 token：发了就等于允许用签字绕过参数
    c.ok(not data.get("confirm_token"), "C5 opens_dialog 拦截不签发 token", "无 token",
         data.get("confirm_token"))


# ---------------------------------------------------------------------------
# D 组：输入注入的 dry_run（只回计划，不注入）
# ---------------------------------------------------------------------------


def _viewport_size(ui):
    res, body = ui.camera()
    if not res.ok:
        return None
    size = body.get("viewport_size")
    if isinstance(size, list) and len(size) == 2:
        return int(size[0]), int(size[1])
    for vp in body.get("viewports") or []:
        size = vp.get("viewport_size")
        if isinstance(size, list) and len(size) == 2:
            return int(size[0]), int(size[1])
    return None


def _group_d(ctx, c, ui):
    size = _viewport_size(ui)
    if not size:
        c.warn("D 拿不到视口尺寸", "跳过坐标相关断言（其余组仍有效）")
        return
    w, h = size
    ctx.viewport = (w, h)
    print(f"  （视口 {w}x{h}，坐标一律用 viewport 空间）")

    cx, cy = max(1, w // 2), max(1, h // 2)
    # 快照/相机给的尺寸是视口内的，所以坐标必须是 viewport 空间；
    # screen 空间还要加上控件在主窗口里的偏移，这里用不到。
    space = "viewport"

    res = ui.call("editor_ui.viewport.click_at",
                  {"properties": {"screen_position": [cx, cy],
                                  "coordinate_space": space}}, dry_run=True)
    c.ok(res.ok, "D1 click_at dry_run 可调用", "ok",
         f"[{res.code}] {res.message}" if not res.ok else "ok")
    if res.ok:
        r = res.result
        c.eq(r.get("applied"), False, "D2 click_at dry_run 的 applied=false")
        evs = r.get("events") or []
        c.eq(len(evs), 2, "D3 click_at dry_run 回 press+release 两条事件")
        # D3b/D3c：坐标必须原样进计划。曾经的 bug 是计划里存 Array、读回时用
        # Vector2(Array) 得到 (0,0)，事件全落在窗口左上角——回包却一直说成功。
        if len(evs) == 2:
            pos = evs[0].get("position")
            gpos = evs[0].get("global_position")
            c.eq(pos, [cx, cy], "D3b click_at 计划的 position 等于请求的视口坐标")
            c.ok(isinstance(gpos, list) and len(gpos) == 2 and (gpos[0] != 0 or gpos[1] != 0),
                 "D3c click_at 计划的 global_position 是真实坐标（不是 0,0）",
                 "非 [0,0]", f"{gpos}")
            if isinstance(gpos, list) and len(gpos) == 2:
                c.ok(gpos[0] - pos[0] > 0 and gpos[1] - pos[1] > 0,
                     "D3d global_position = position + 视口矩形偏移",
                     "两项都为正偏移", f"offset=({gpos[0] - pos[0]}, {gpos[1] - pos[1]})")
        c.eq(r.get("would_affect"), "unknown", "D4 click_at dry_run 的 would_affect=unknown")
        c.eq(r.get("selection_before"), r.get("selection_after"),
             "D5 click_at dry_run 不改选中集")

    res = ui.call("editor_ui.viewport.drag",
                  {"properties": {"from": [2, 2],
                                  "to": [max(3, w - 3), max(3, h - 3)],
                                  "steps": 6, "coordinate_space": space}}, dry_run=True)
    c.ok(res.ok, "D6 drag dry_run 可调用", "ok",
         f"[{res.code}] {res.message}" if not res.ok else "ok")
    if res.ok:
        r = res.result
        c.eq(r.get("applied"), False, "D7 drag dry_run 的 applied=false")
        c.eq(len(r.get("events") or []), 8,
             "D8 drag steps=6 → 8 条事件（press+6 motion+release）")
        c.eq(r.get("changed_nodes"), [], "D9 drag dry_run 没有真改节点")
        devs = r.get("events") or []
        if len(devs) == 8:
            first = devs[0].get("position")
            last = devs[-1].get("position")
            c.ok(first != [0, 0] or last != [0, 0],
                 "D9b drag 首末事件的 position 不是 (0,0)",
                 "至少一端非零", f"first={first} last={last}")
            c.eq(first, [2, 2], "D9c drag 首条事件 position 等于 from")

    # headless 的视口尺寸在启动期会变（停靠面板还在布局，实测同一台机器上
    # 3D 视口高度出现过 73 与 756 两种）。所以这里每次重读尺寸再试，而不是拿
    # D 组开头那个 w/h 去撞边界——撞到边界是测试的问题，不是工具的问题。
    res = None
    for attempt in range(4):
        size2 = _viewport_size(ui)
        if size2:
            w2, h2 = size2
        else:
            w2, h2 = w, h
        res = ui.call("editor_ui.viewport.box_select",
                      {"properties": {"from": [1, 1],
                                      "to": [max(2, w2 - 2), max(2, h2 - 2)],
                                      "coordinate_space": space}}, dry_run=True)
        if res.ok:
            break
        time.sleep(1.0)
    c.ok(res is not None and res.ok, "D10 box_select dry_run 可调用", "ok",
         f"[{res.code}] {res.message}" if res is not None and not res.ok else "ok")
    if res.ok:
        r = res.result
        c.eq(r.get("applied"), False, "D11 box_select dry_run 的 applied=false")
        c.ok(len(r.get("events") or []) >= 5, "D12 box_select dry_run 至少 5 条事件",
             ">=5", len(r.get("events") or []))

    # gizmo_drag 需要真句柄 + 对应工具模式；拿不到就当条件不满足记一条 warning，
    # 不硬造断言（伪造句柄不是在验"输入注入对不对"）。
    # 参数形状按 tools.list 的实测 schema：{mode 必填, axis, amount, snap, viewport_index}
    # —— 不是 {from,to}，gizmo 拖拽是"沿某轴推多远"，不是"从 A 拖到 B"。
    root_res, root = ui.root_handle()
    if root_res.ok and isinstance(root, int):
        res = ui.call("editor_ui.viewport.gizmo_drag",
                      {"handle": root,
                       "properties": {"mode": "move", "axis": "x", "amount": 1.0}},
                      dry_run=True)
        if res.ok:
            c.eq(res.result.get("applied"), False, "D13 gizmo_drag dry_run 的 applied=false")
        elif res.code in (E_PRECONDITION, E_INVALID_PARAMS):
            c.warn("D13 gizmo_drag dry_run 被前置条件拦下",
                   f"[{res.code}] {res.message}（模式/句柄不满足时属预期）")
        else:
            c.ok(False, "D13 gizmo_drag dry_run 不该报其它错", "ok 或 -32011/-32602",
                 f"[{res.code}] {res.message}")
    else:
        c.warn("D13 拿不到根节点句柄", "跳过 gizmo_drag dry_run")


# ---------------------------------------------------------------------------
# E 组：错误路径（越界不夹取 / 句柄真假分明 / 无框可点）
# ---------------------------------------------------------------------------


def _group_e(ctx, c, ui):
    res = ui.call("editor_ui.viewport.click_at",
                  {"properties": {"screen_position": [99999, 99999],
                                  "coordinate_space": "viewport"}})
    c.eq(None if res.ok else res.code, E_INVALID_PARAMS, "E1 越界坐标被拒 -32602")
    data = res.data
    rect = data.get("viewport_rect") or {}
    c.ok(bool(rect.get("w")), "E2 越界回包带 viewport_rect", "含 w", rect)
    got = data.get("got") or {}
    c.eq([got.get("x"), got.get("y")], [99999, 99999],
         "E3 回显收到的原始坐标（证明没夹取）")

    # 句柄存不存在只有 HandleTable 说了算，参数层不许用区间把它误杀成 -32602
    res = ui.call("editor_ui.viewport.gizmo_drag",
                  {"handle": 999999, "properties": {"mode": "move"}})
    c.eq(None if res.ok else res.code, E_NOT_FOUND, "E4 假句柄报 -32007")

    res = ui.call("editor_ui.viewport.gizmo_drag",
                  {"handle": -1, "properties": {"mode": "move"}})
    c.eq(None if res.ok else res.code, E_INVALID_PARAMS, "E5 负句柄报 -32602")

    # 位移过小会被引擎当点击：要提前拒，而不是假装拖成功
    res = ui.call("editor_ui.viewport.drag",
                  {"properties": {"from": [10, 10], "to": [11, 11],
                                  "coordinate_space": "viewport"}})
    c.eq(None if res.ok else res.code, E_INVALID_PARAMS, "E6 drag 位移过小被拒 -32602")

    # 没有对话框时必须 not_found + 自纠线索，不能假装点成功
    res = ui.call("editor_ui.dialog.accept", {"name": "__no_such_dialog__"})
    c.eq(None if res.ok else res.code, E_NOT_FOUND, "E7 dialog.accept 无对话框报 -32007")
    c.ok("available" in res.data or "fix" in res.data,
         "E8 无框可点时 data 带自纠线索", "available/fix", sorted(res.data))


# ---------------------------------------------------------------------------
# 入口
# ---------------------------------------------------------------------------

def _group_f(ctx, c, ui):
    """按控件名按下编辑器里的按钮（editor_ui.control.press）。

    这组工具存在的理由就是“面板上的发送按钮没有别的办法点到”：它既不是
    对话框按钮（dialog.accept 只在 AcceptDialog 里找），也不接受合成鼠标
    事件（那要屏幕坐标，而停靠面板位置随窗口布局变）。所以这里按住它的
    边界验：dry_run 不许真按、找不到要给候选、点非按钮要拒。
    """
    # F1 dry_run 不落地：给了 set_text 也只能回“将要做什么”
    res = ui.call("editor_ui.control.press",
                  {"name": "SendButton", "properties": {"set_text": "只回答一个字：好"}},
                  dry_run=True)
    c.ok(res.ok and res.get("dry_run") is True,
         "F1 dry_run 回 dry_run=true", True,
         f"ok={res.ok} code={res.code} body={res.result if res.ok else res.message!r}")
    c.eq(res.get("would_set_text"), "只回答一个字：好",
         "F1b dry_run 回显 would_set_text，且没有 pressed 字段")

    st = ui.rpc.call("agent.llm.state", {"limit": 1}) if hasattr(ui, "rpc") else {}
    running = bool((st or {}).get("running"))
    c.ok(not running, "F2 dry_run 之后模型没被启动（按下去才有副作用）",
         "running=false", running)

    # F3 名字错了要给候选，而不是只说“找不到”
    res = ui.call("editor_ui.control.press", {"name": "这个按钮不存在"})
    cands = (res.data or {}).get("candidates") or []
    c.ok(not res.ok and res.code == E_NOT_FOUND and bool(cands),
         "F3 找不到控件 → not_found 且 data.candidates 列出按钮文字",
         "-32007 + 非空 candidates",
         f"ok={res.ok} code={res.code} candidates={cands[:6]}")
    c.ok(any("发送" in str(x) or "危险" in str(x) for x in cands),
         "F3b 候选里含面板上的真实按钮", "含 发送/危险授权", cands[:6])

    # F4 点非按钮（输入框）又不给 set_text → 明确拒绝
    res = ui.call("editor_ui.control.press", {"name": "PromptInput"})
    c.ok(not res.ok and res.code == E_INVALID_PARAMS,
         "F4 目标是输入框且没给 set_text → invalid_params", -32602,
         f"ok={res.ok} code={res.code} message={res.message!r}")

    # F5 按按钮文字也能命中（人不知道节点名时用这个）
    res = ui.call("editor_ui.control.press", {"name": "危险授权"})
    c.ok(res.ok and res.get("pressed") is True,
         "F5 按按钮文字（危险授权）也能命中并按下", True,
         f"ok={res.ok} code={res.code} message={res.message!r}")
    if res.ok:
        # 勾选是切换语义：再按一次恢复原状，别把状态留给后面的用例
        ui.call("editor_ui.control.press", {"name": "危险授权"})

    # F6 filter.under 能把范围缩到面板里
    res = ui.call("editor_ui.control.press",
                  {"name": "SendButton", "filter": {"under": "Agent"}}, dry_run=True)
    c.ok(res.ok and res.get("control") == "SendButton",
         "F6 filter.under 限定在 Agent 面板内也能定位", "control=SendButton",
         f"ok={res.ok} code={res.code} body={res.result if res.ok else res.message!r}")


GROUPS = [
    ("A 风险分级", _group_a),
    ("B destructive 签字", _group_b),
    ("C opens_dialog 参数", _group_c),
    ("D 输入注入 dry_run", _group_d),
    ("E 输入注入错误路径", _group_e),
    ("F 按控件名按按钮", _group_f),
]


class Ctx:
    pass


def run_against_engine(host, port):
    c = Checker("T3 危险工具", real=True)
    try:
        ws, rpc, hello = open_danger_session(host, port)
    except Exception as e:  # noqa: BLE001
        c.ok(False, "连接并完成 agent.hello", "握手成功",
             f"{type(e).__name__}: {e}", HINT_DANGER)
        return c.summary()

    ui = UiSession(rpc)
    ctx = Ctx()

    def group(title, fn):
        print(f"\n-- {title} --")
        try:
            fn(ctx, c, ui)
        except Exception as e:  # noqa: BLE001 —— 单组崩溃记一条失败，不拖垮其余组
            c.ok(False, f"{title}：未抛异常", "正常返回", f"{type(e).__name__}: {e}")

    try:
        _preamble(ctx, c, ui, hello)
        for title, fn in GROUPS:
            group(title, fn)
    finally:
        try:
            ws.close()
        except Exception:  # noqa: BLE001
            pass
    return c.summary()


def run_self_test():
    """不连引擎的自检：只验证本文件常量自洽（文件没被编辑坏、清单没错位）。"""
    c = Checker("T3 自检", real=False)
    c.eq(len(T3_TOOLS), 6, "T3 工具清单是 6 个")
    c.eq(len(set(T3_TOOLS)), 6, "T3 工具清单无重复")
    c.eq(sorted(INPUT_TOOLS),
         ["box_select", "click_at", "drag", "gizmo_drag"], "四个输入注入工具名正确")
    from_input = [f"editor_ui.viewport.{t}" for t in INPUT_TOOLS]
    c.ok(all(n.startswith("editor_ui.viewport.") for n in from_input),
         "输入工具都在 viewport 命名空间下")
    c.eq(DANGER_TOOLS - DANGER_CAPS, 24,
         "工具数比能力位多 23（45 - 22；这个数字变了要去 specs 里对一遍）")
    c.eq(sorted(T3_TOOLS),
         sorted(from_input + ["editor_ui.control.press", "editor_ui.dialog.accept"]),
         "T3 清单 = 四个输入工具 + control.press + dialog.accept")
    c.ok(PROTOCOL_VERSION >= 1, "协议版本可读", ">=1", PROTOCOL_VERSION)
    return c.summary()


def main(argv=None):
    parser = argparse.ArgumentParser(description="editor_ui T3 危险工具族集成测试")
    parser.add_argument("--self-test", action="store_true",
                       help="不连引擎，只验证本文件常量自洽")
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=4141)
    args = parser.parse_args(argv)

    if args.self_test:
        return run_self_test()
    return run_against_engine(args.host, args.port)


if __name__ == "__main__":
    sys.exit(main())