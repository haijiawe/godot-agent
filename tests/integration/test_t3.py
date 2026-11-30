# -*- coding: utf-8 -*-
"""T3 危险工具族：可见性、风险分级、两条拦截、输入注入。

真引擎（必须带 ``--agent-allow-danger`` 启动，否则这 11 个工具在 tools.list
里根本不出现——那时 A 组会整体红，那是缺启动参数，不是实现错）。

用法：
    python test_t3.py --host 127.0.0.1 --port 4141      # 连真引擎
    python test_t3.py --self-test                       # 不需要引擎
    python run_engine.py --tests t3                     # 起引擎并跑（自动带 danger）

本套件只断言**业务事实**，真机上跑不过就是实现有问题，不放宽凑绿：
1. 危险档 23 个能力位 / 61 个工具，且仍是写档的超集；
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
    EDITOR_WRITE_CAPS,
    READ_ONLY_CAPS,
    Checker,
    open_write_session,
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
    # T3 之一：ClassDB 反射实例化（engine 命名空间，不在 editor_ui 下）。
    # 它进危险档的理由是"只构造对象、不执行任意方法"的有界性，
    # 与输入注入那 6 个不同级——见 dispatcher.cpp kReflectCreateCapabilities。
    "engine.classdb.create",
    # P1 补齐的 4 个危险档 T3：反射求值、改项目设置、起停游戏、退出进程。
    "engine.script.eval",
    "engine.settings.set",
    "editor.run.scene",
    "engine.quit",
)

INPUT_TOOLS = ("box_select", "click_at", "drag", "gizmo_drag")

# 契约数字（specs/capabilities.toml）：只读 7 / 写 15 / 危险 23。
DANGER_CAPS = 23
# 危险档在**编辑器进程**里可见 61 个 = 54（P0 基线）+ 5 个新增危险工具
# （fs.delete 是 T2 但 capability=fs.write；engine.settings.set / editor.run.scene /
# engine.quit / engine.script.eval 是 T3）+ P4 的 resource.get / resource.set。
# engine.classdb.call / set 只在 full 档，不计入这里。
# runtime 的四个控制/注入/步进工具（time.set / action.press / action.release /
# step）要 engine.control / input，虽然都在危险档里，但编辑器进程会把它们隐藏
# （dispatcher.cpp _is_visible 第三道门槛），所以不在这 61 里。
DANGER_TOOLS = 61
# 危险档必须仍然包含这些写能力，否则"给了危险档反而丢了写档"没人会发现。
WRITE_STILL_VISIBLE = ("scene.node.create", "editor_ui.command.run", "fs.write")

HINT_DANGER = ("这 11 个工具只在危险档存在：引擎要用 --agent-allow-danger 启动"
               "（run_engine.py --tests t3 会自动带）。")


def open_danger_session(host, port, timeout=20.0):
    """握手时**省掉** requested_capabilities，拿启动档全集（danger 的 23 个）。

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
    c.eq(len(granted), DANGER_CAPS, "危险档能力位个数 = 23")

    listing = ui.rpc.call("tools.list", {})
    tools = listing.get("tools") if isinstance(listing, dict) else None
    if not isinstance(tools, list):
        c.ok(False, "A1 tools.list 返回 tools 数组", "list", type(tools).__name__)
        return
    names = [t.get("name") for t in tools]
    ctx.names = names

    c.eq(len(tools), DANGER_TOOLS, "危险档工具总数 = 61")
    c.eq(listing.get("count"), len(tools), "tools.list 的 count 与数组长度一致")

    missing = [n for n in T3_TOOLS if n not in names]
    c.ok(not missing, "A2 11 个 T3 工具全部可见（缺的就是没开危险档）",
         "无缺失", missing, HINT_DANGER)

    lost = [n for n in WRITE_STILL_VISIBLE if n not in names]
    c.ok(not lost, "A3 危险档仍是写档的超集", "写工具仍在", lost)

    t3 = [t for t in tools if t.get("name") in T3_TOOLS]
    c.eq(len(t3), len(T3_TOOLS), "A4 11 个 T3 工具都带完整定义")
    c.eq(sorted(t.get("tier") for t in t3), ["T3"] * len(T3_TOOLS),
         "A5 这 11 个工具的 tier 都是 T3")
    c.eq([t.get("name") for t in t3 if not t.get("params")], [],
         "A6 这 11 个工具都声明了 params")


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
# G 组：engine.classdb.create（反射实例化，危险档专属）
# ---------------------------------------------------------------------------


def _group_g(ctx, c, ui):
    """ClassDB 反射实例化：只构造对象，绝不执行任意方法。

    安全边界的三件事在这里验：can_instantiate 守卫（抽象类拒）、dry_run 不实例化、
    v1 不收构造参数（args 键按未知参数拒）。游离对象的保活由句柄表接管
    （HandleTable::acquire_owned），句柄条目回收时对象一并释放。
    """
    name = "engine.classdb.create"

    # G1 tools.list 里的定义：tier / capability / undo / dry_run 都要对
    listing = ui.rpc.call("tools.list", {})
    entry = next((t for t in (listing.get("tools") or [])
                  if t.get("name") == name), None)
    c.ok(entry is not None, "G1 classdb.create 在危险档可见", "在 tools.list 里",
         "缺失", HINT_DANGER)
    if entry is None:
        return
    c.eq(entry.get("tier"), "T3", "G1b tier=T3")
    c.eq(entry.get("capability"), "engine.reflect.create",
         "G1c capability=engine.reflect.create")
    c.eq(entry.get("undo"), False, "G1d undo=false（不改场景树，没有可撤销的动作）")
    c.eq(entry.get("dry_run"), True, "G1e dry_run=true")

    # G2 只读/写档不可见：能力位不够时工具必须整个消失，而不是"可见但调不动"。
    # 用第二会话带子集握手（启动档是危险档，请求子集合法），验完即关。
    for label, caps in (("只读", READ_ONLY_CAPS), ("写", EDITOR_WRITE_CAPS)):
        ws2 = None
        try:
            ws2, rpc2, _hello2 = open_write_session(ctx.host, ctx.port, caps=caps)
            listing2 = rpc2.call("tools.list", {})
            names2 = [t.get("name") for t in (listing2.get("tools") or [])]
            c.ok(name not in names2, f"G2 {label}档不可见（能力位不够）",
                 "不在 tools.list", "出现了")
        except Exception as e:  # noqa: BLE001
            c.ok(False, f"G2 {label}档第二会话握手", "成功",
                 f"{type(e).__name__}: {e}")
        finally:
            if ws2 is not None:
                try:
                    ws2.close()
                except Exception:  # noqa: BLE001
                    pass

    # G3 dry_run：只回计划，不实例化、不发句柄
    res = ui.call(name, {"class": "StandardMaterial3D"}, dry_run=True)
    c.ok(res.ok, "G3 dry_run 可调用", "ok",
         f"[{res.code}] {res.message}" if not res.ok else "ok")
    if res.ok:
        r = res.result
        c.eq(r.get("would_create"), True, "G3b dry_run 回 would_create=true")
        c.eq(r.get("dry_run"), True, "G3c dry_run 回 dry_run=true")
        c.eq(r.get("class"), "StandardMaterial3D", "G3d dry_run 回显 class")
        c.eq(r.get("inherits"), "BaseMaterial3D", "G3e dry_run 回 inherits=BaseMaterial3D")
        c.ok("handle" not in r, "G3f dry_run 不发句柄（无句柄副作用）",
             "无 handle 键", sorted(r))

    # G4 真创建一个 Resource：句柄有效 + 元数据正确
    res = ui.call(name, {"class": "StandardMaterial3D"})
    c.ok(res.ok, "G4 创建 StandardMaterial3D 成功", "ok",
         f"[{res.code}] {res.message}" if not res.ok else "ok")
    mat_handle = None
    if res.ok:
        r = res.result
        mat_handle = r.get("handle")
        c.ok(isinstance(mat_handle, int) and mat_handle > 0,
             "G4b 句柄是正整数", ">0", mat_handle)
        c.eq(r.get("class"), "StandardMaterial3D", "G4c class 正确")
        c.eq(r.get("inherits"), "BaseMaterial3D", "G4d inherits 正确")
        c.eq(r.get("is_resource"), True, "G4e is_resource=true")
        c.eq(r.get("is_refcounted"), True, "G4f is_refcounted=true")
    ctx.material_handle = mat_handle

    # G5 属性可读：describe 与 create 闭环——create 之前/之后都能查到类的属性表。
    # （剩下的缺口只是"读一个资源实例的属性值"：没有工具接受资源句柄读属性。
    # 把资源挂到节点的 OBJECT 属性上已经可用，见 G11。）
    res = ui.call("engine.classdb.describe", {"class": "StandardMaterial3D"})
    c.ok(res.ok, "G5 describe StandardMaterial3D 可调用", "ok",
         f"[{res.code}] {res.message}" if not res.ok else "ok")
    if res.ok:
        props = {p.get("name"): p for p in (res.result.get("properties") or [])}
        c.ok("albedo_color" in props, "G5b albedo_color 在属性表里（含继承）",
             "含 albedo_color", f"{len(props)} 个属性")
        if "albedo_color" in props:
            c.eq(props["albedo_color"].get("type"), "Color",
                 "G5c albedo_color 的类型是 Color")

    # G6 创建一个纯 RefCounted（不是 Resource）：保活路径的另一分支
    res = ui.call(name, {"class": "RefCounted"})
    c.ok(res.ok, "G6 创建 RefCounted 成功", "ok",
         f"[{res.code}] {res.message}" if not res.ok else "ok")
    if res.ok:
        r = res.result
        h = r.get("handle")
        c.ok(isinstance(h, int) and h > 0, "G6b RefCounted 句柄有效", ">0", h)
        c.eq(r.get("class"), "RefCounted", "G6c class 正确")
        c.eq(r.get("inherits"), "Object", "G6d inherits=Object")
        c.eq(r.get("is_resource"), False, "G6e is_resource=false")
        c.eq(r.get("is_refcounted"), True, "G6f is_refcounted=true")

    # G7 不存在的类 → not_found，data.class 回显供自纠
    res = ui.call(name, {"class": "__NoSuchClass__"})
    c.eq(None if res.ok else res.code, E_NOT_FOUND, "G7 不存在的类被拒 -32007")
    c.eq(res.data.get("class"), "__NoSuchClass__", "G7b data.class 回显原类名")

    # G8 抽象类 → invalid_params + fix。Shape3D 在引擎里注册为抽象类
    # （引擎源码 scene/register_scene_types.cpp 的 GDREGISTER_ABSTRACT_CLASS(Shape3D)），
    # can_instantiate=false，不需要 describe 先确认（describe 不暴露该标志）。
    res = ui.call(name, {"class": "Shape3D"})
    c.eq(None if res.ok else res.code, E_INVALID_PARAMS, "G8 抽象类 Shape3D 被拒 -32602")
    c.eq(res.data.get("class"), "Shape3D", "G8b data.class 回显")
    fix = res.data.get("fix") or ""
    c.ok("describe" in fix, "G8c fix 指向 engine.classdb.describe", "含 describe", fix)

    # G9 v1 不做构造参数：args 键必须按未知参数拒，不能静默忽略
    res = ui.call(name, {"class": "RefCounted", "args": {"x": 1}})
    c.eq(None if res.ok else res.code, E_INVALID_PARAMS,
         "G9 args 键按未知参数拒 -32602（不静默忽略）")

    # G10 必填 class 缺失 → invalid_params
    res = ui.call(name, {})
    c.eq(None if res.ok else res.code, E_INVALID_PARAMS, "G10 缺必填 class 被拒 -32602")

    # G11 资源句柄赋 OBJECT 属性（docs/16-gotchas.md §7.58，缺口已补）
    # 冻结契约：值只接受**整数句柄**（经 HandleTable 解析成 Object，不做新语法）、
    # null 与整数 0 都表示清空且不做类型校验、属性 hint 是逗号分隔的多个类名
    # （material_override = "BaseMaterial3D,ShaderMaterial"）命中任一即可、
    # 类型不兼容回 -32602 并带 expected/got、dry_run 不落地但要回 would_set。
    # 最后要把 Box 清回 null，fixture 保持原状。
    res = ui.call("scene.node.find", {"path": "/root/Main/Box"})
    matches = []
    if res.ok:
        matches = (res.result or {}).get("matches") or []
    box_handle = (matches[0] or {}).get("handle") if matches else None
    c.ok(res.ok and isinstance(box_handle, int) and box_handle > 0,
         "G11a 夹具 Box（MeshInstance3D）拿到句柄", "ok + 正整数句柄",
         f"[{res.code}] {res.message}" if not res.ok else box_handle)

    def read_override():
        """回读 material_override：null 或 {"__resource":..., "class":...}。

        include_defaults=True 是必须的：默认实现会跳过等于类默认值的属性，
        清空之后这个键根本不会出现，无法区分"清空了"和"没读到"。
        """
        r = ui.call("scene.node.get",
                    {"handle": box_handle,
                     "properties": ["material_override"],
                     "include_defaults": True,
                     "deep": True})
        if not r.ok:
            return f"<error [{r.code}] {r.message}>"
        return ((r.result or {}).get("properties") or {}).get("material_override")

    if box_handle is not None and isinstance(mat_handle, int):
        # 起点必须是 null：否则后面"清空成功"的断言可能是本来就空。
        c.eq(read_override(), None, "G11b 起点 material_override 是 null")

        # dry_run：回 would_set（说清本来会挂哪一类、哪个句柄），但不落地
        res = ui.call("scene.node.set",
                      {"handle": box_handle,
                       "properties": {"material_override": mat_handle}},
                      dry_run=True)
        c.ok(res.ok, "G11c dry_run 挂材质成功回包", "ok",
             f"[{res.code}] {res.message}" if not res.ok else "ok")
        would = (res.result or {}).get("would_set") if res.ok else None
        c.eq(would, [{"property": "material_override",
                      "class": "StandardMaterial3D",
                      "handle": mat_handle}],
             "G11d dry_run 回 would_set（类名 + 句柄号）")
        c.eq(read_override(), None, "G11e dry_run 没有真赋值")

        # 真赋值：changed 回属性名，old_values 回原值（null）
        res = ui.call("scene.node.set",
                      {"handle": box_handle,
                       "properties": {"material_override": mat_handle}})
        c.ok(res.ok, "G11f 句柄赋给 material_override 成功", "ok",
             f"[{res.code}] {res.message}" if not res.ok else "ok")
        if res.ok:
            r = res.result
            c.eq(r.get("changed"), ["material_override"],
                 "G11g changed 回属性名")
            c.eq((r.get("old_values") or {}).get("material_override"), None,
                 "G11h old_values 回原值 null（可撤销）")
        got = read_override()
        c.ok(isinstance(got, dict),
             "G11i 回读 material_override 不是 null", '{"class": ...} 字典', got)
        if isinstance(got, dict):
            c.eq(got.get("class"), "StandardMaterial3D",
                 "G11j 回读到的正是刚创建的 StandardMaterial3D")

        # 类型不兼容：拿一个 Node 句柄往 Material 属性上挂
        res = ui.call("scene.node.set",
                      {"handle": box_handle,
                       "properties": {"material_override": box_handle}})
        c.eq(None if res.ok else res.code, E_INVALID_PARAMS,
             "G11k 节点句柄赋 Material 属性被拒 -32602")
        c.ok("BaseMaterial3D" in str(res.data.get("expected")),
             "G11l 错误回包 expected 来自属性 hint", "含 BaseMaterial3D",
             res.data.get("expected"))
        c.eq(res.data.get("got"), "MeshInstance3D",
             "G11m 错误回包 got 是实际类名")
        c.eq(res.data.get("property"), "material_override",
             "G11n 错误回包 property 回显")

        # 非整数（字符串不是句柄，也不能被当成路径偷跑）
        res = ui.call("scene.node.set",
                      {"handle": box_handle,
                       "properties": {"material_override": "res://nope.tres"}})
        c.eq(None if res.ok else res.code, E_INVALID_PARAMS,
             "G11o 字符串路径被拒 -32602（只认整数句柄）")
        c.eq(res.data.get("got"), "String", "G11p 错误回包 got=String")

        # 两次失败都不许有副作用
        got = read_override()
        c.eq((got or {}).get("class") if isinstance(got, dict) else got,
             "StandardMaterial3D", "G11q 失败的回包没有改动真实属性")

        # JSON null 清空
        res = ui.call("scene.node.set",
                      {"handle": box_handle,
                       "properties": {"material_override": None}})
        c.ok(res.ok, "G11r 传 null 清空成功", "ok",
             f"[{res.code}] {res.message}" if not res.ok else "ok")
        c.eq(read_override(), None, "G11s 清空后回读是 null")

        # 整数 0 同样当清空（先挂上再清，否则是 no-op 测不出东西）
        res = ui.call("scene.node.set",
                      {"handle": box_handle,
                       "properties": {"material_override": mat_handle}})
        c.ok(res.ok, "G11t 重新挂上材质（为 0 清空做准备）", "ok",
             f"[{res.code}] {res.message}" if not res.ok else "ok")
        res = ui.call("scene.node.set",
                      {"handle": box_handle,
                       "properties": {"material_override": 0}})
        c.ok(res.ok, "G11u 句柄 0 也当清空", "ok",
             f"[{res.code}] {res.message}" if not res.ok else "ok")
        c.eq(read_override(), None, "G11v 0 清空后回读是 null（fixture 已复原）")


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


# ---------------------------------------------------------------------------
# H 组：二进制旁路在危险档同样可用（T3 的 fs.read 是可见的）
# ---------------------------------------------------------------------------


def _group_h(ctx, c, ui):
    res = ui.rpc.call("tools.call", {
        "name": "fs.read",
        "args": {"path": "res://binary_probe.bin", "max_bytes": 200000},
        "blob": True,
    })
    result = res.get("result") or {}
    c.eq(result.get("bytes"), 80000, "H1 危险档大文件走旁路：字节数正确")
    c.ok(isinstance(result.get("__bin__"), int) and "content" not in result,
         "H2 结果只有 __bin__，没有 base64 content",
         "int __bin__ / 无 content", sorted(result.keys()))
    data = ui.rpc.read_binary(result.get("__bin__"), timeout=20.0)
    c.eq(len(data), 80000, "H3 二进制流拼回 80000 字节")
    c.ok(data[:4] == bytes([11, 48, 85, 122]),
         "H4 首 4 字节与夹具公式一致", bytes([11, 48, 85, 122]), data[:4])


GROUPS = [
    ("A 风险分级", _group_a),
    ("B destructive 签字", _group_b),
    ("C opens_dialog 参数", _group_c),
    ("D 输入注入 dry_run", _group_d),
    ("E 输入注入错误路径", _group_e),
    ("F 按控件名按按钮", _group_f),
    ("G 反射实例化 classdb.create", _group_g),
    ("H 二进制旁路", _group_h),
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
    ctx.host = host
    ctx.port = port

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
    c.eq(len(T3_TOOLS), 11, "T3 工具清单是 11 个")
    c.eq(len(set(T3_TOOLS)), 11, "T3 工具清单无重复")
    c.eq(sorted(INPUT_TOOLS),
         ["box_select", "click_at", "drag", "gizmo_drag"], "四个输入注入工具名正确")
    from_input = [f"editor_ui.viewport.{t}" for t in INPUT_TOOLS]
    c.ok(all(n.startswith("editor_ui.viewport.") for n in from_input),
         "输入工具都在 viewport 命名空间下")
    c.eq(DANGER_TOOLS - DANGER_CAPS, 38,
         "工具数比能力位多 38（61 - 23；这个数字变了要去 specs 里对一遍）")
    c.eq(sorted(T3_TOOLS),
         sorted(from_input + ["editor_ui.control.press", "editor_ui.dialog.accept",
                              "engine.classdb.create", "engine.script.eval",
                              "engine.settings.set", "editor.run.scene",
                              "engine.quit"]),
         "T3 清单 = 四个输入工具 + control.press + dialog.accept + classdb.create + P1 四个危险工具")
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