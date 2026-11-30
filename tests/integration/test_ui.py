"""editor_ui 工具族的集成测试（M4 / UI 层）。

断言依据：``specs/tools/editor_ui.toml`` 的冻结契约 + AGENTS.md §7.20
（"动作要按控件、结果要读回来"）。两种跑法：

    python -X utf8 tests/integration/test_ui.py --self-test
        # 假服务端，秒级，不启引擎。同时用"缺陷注入"证明每条关键断言不是恒真。
    python -X utf8 tests/integration/test_ui.py --host 127.0.0.1 --port 4271
        # 真引擎（必须带 --agent-write 启动，否则写工具在 tools.list 里根本不出现）

本文件只测**契约的可观测行为**：工具可见性、dry_run 语义、applied 语义、
读回来的真实状态、以及错误回包能不能自纠。不测引擎内部实现。

一条重要的纪律（任务书要求）：真机上不成立的断言**不许放宽凑绿**。
所以这里的每条断言都写成"业务事实"，跑不过就是跑不过。
"""

import argparse
import sys

for _s in (sys.stdout, sys.stderr):
    try:
        _s.reconfigure(encoding="utf-8")
    except (AttributeError, OSError):
        pass

import time  # noqa: E402
from pathlib import Path  # noqa: E402

sys.path.insert(0, str(Path(__file__).resolve().parent))  # noqa: E402

from m3_helpers import (  # noqa: E402
    E_CONFIRM,  # noqa: F401  （保留：破坏性命令的二次确认路径也在这里断言过）
    E_INVALID_PARAMS,
    E_NOT_FOUND,
    E_PRECONDITION,
    Checker,
)
from ws_client import FakeServer  # noqa: E402
from ui_helpers import (  # noqa: E402
    SELF_HEAL_KEYS,
    UI_CAPS,
    UI_DRY_RUN_TOOLS,
    UI_TOOL_NAMES,
    UIHandler,
    UiSession,
    data_has_self_heal,
    message_is_specific,
    open_ui_session,
    self_heal_evidence,
)

# 场景打开失败时最常见的原因，直接写进断言而不是让读者去猜。
HINT_SCENE = "headless 编辑器启动时没有打开场景；先 tools.call editor.scene.open {path: res://main.tscn}"
HINT_WRITE = "写工具不可见通常是没带 --agent-write，或二进制是旧的"


def _near(a, b, tol=1e-6):
    """浮点近似相等（引擎侧用 Math::is_equal_approx 做同类比对）。"""
    try:
        fa, fb = float(a), float(b)
    except (TypeError, ValueError):
        return a == b
    if a is None or b is None:
        return False
    return abs(fa - fb) <= tol * max(1.0, abs(fa), abs(fb))


def _diff(expected, actual, limit=8):
    """把一个集合差异收成一行，便于放进断言的实际值里。"""
    missing = sorted(set(expected) - set(actual))
    extra = sorted(set(actual) - set(expected))
    parts = []
    if missing:
        parts.append("少 " + ", ".join(missing[:limit]))
    if extra:
        parts.append("多 " + ", ".join(extra[:limit]))
    return "；".join(parts) if parts else "无差异"


class Ctx:
    """跨组共享的基线（每组都从"当前真实状态"出发，不写死期望值）。"""

    def __init__(self):
        self.hello = {}
        self.snap0 = {}
        self.mode0 = None
        self.nodes0 = None
        self.scene_opened_here = False


# ---------------------------------------------------------------------------
# 前置
# ---------------------------------------------------------------------------

def _preamble(ctx, c, ui, hello):
    """记录基线：握手结果、场景节点数、吸附状态、当前工具模式。

    headless 编辑器启动时没有打开场景（AGENTS §7.9），而 F 组要用
    scene.tree.get 的根句柄、J 组要比较节点数，所以这里显式打开 fixture 场景。
    """
    ctx.hello = hello or {}
    granted = ctx.hello.get("capabilities") or []
    c.ok(set(granted) == set(UI_CAPS) and len(granted) == len(UI_CAPS),
         "A0 握手授予的 8 个能力位与所请一致",
         f"{len(UI_CAPS)} 个：{'/'.join(UI_CAPS)}",
         f"{len(granted)} 个：{'/'.join(sorted(granted))}",
         "specs/capabilities.toml [profiles.editor]")

    res, body = ui.tree(depth=8)
    nodes = (body or {}).get("nodes") or []
    if not nodes:
        opened = ui.call("editor.scene.open", {"path": "res://main.tscn"})
        ctx.scene_opened_here = True
        if not opened.ok:
            c.ok(False, "A0b 打开 fixture 场景", "editor.scene.open 成功",
                 f"[{opened.code}] {opened.message}", HINT_SCENE)
        res, body = ui.tree(depth=8)
        nodes = (body or {}).get("nodes") or []
    ctx.nodes0 = len(nodes) if isinstance(nodes, list) else None
    c.ok(bool(nodes), "A0b 场景已打开且能读到节点",
         "至少 1 个节点（fixture 是 7 个）", f"{ctx.nodes0} 个节点",
         HINT_SCENE + ("（本套件已自动 open）" if ctx.scene_opened_here else ""))

    res, snap = ui.snap()
    ctx.snap0 = dict(snap or {})
    c.ok(res.ok and isinstance(snap, dict) and "translate" in snap,
         "A0c 能读到吸附状态（snap 段）",
         "snap 段含 translate/rotate/scale/grid",
         f"[{res.code}] {res.message}" if not res.ok else sorted(snap),
         "editor_ui.state.snapshot 的 filter.sections=['snap']")

    res, mode = ui.tool_mode()
    ctx.mode0 = mode
    c.ok(res.ok and isinstance(mode, str) and mode,
         "A0d 能读到当前工具模式",
         "一个非空字符串（select/move/...）", repr(mode))


# ---------------------------------------------------------------------------
# A 可见性
# ---------------------------------------------------------------------------

def _group_a(ctx, c, ui):
    """22 个工具全部可见；元数据字段齐全；dry_run/undo 声明正确。"""
    # tools.list 不是工具，是元信息方法，直接走 rpc（不经过 tools.call 信封）。
    try:
        listing = ui.rpc.call("tools.list", {})
    except Exception as e:  # noqa: BLE001
        c.ok(False, "A1 tools.list 可调用", "返回 tools 数组",
             f"{type(e).__name__}: {e}")
        return
    tools = listing.get("tools") if isinstance(listing, dict) else None
    tools = tools if isinstance(tools, list) else []
    count = listing.get("count") if isinstance(listing, dict) else None
    c.ok(isinstance(count, int) and count == len(tools),
         "A2 tools.list 的 count 与数组长度一致", len(tools), count)

    entries = [t for t in tools if isinstance(t, dict)
               and str(t.get("name", "")).startswith("editor_ui.")]
    names = [t.get("name") for t in entries]
    c.ok(set(names) == set(UI_TOOL_NAMES),
         "A3 22 个 editor_ui 工具全部可见",
         f"{len(UI_TOOL_NAMES)} 个：{'/'.join(UI_TOOL_NAMES)}",
         f"{len(names)} 个：{_diff(UI_TOOL_NAMES, names)}",
         "specs/tools/editor_ui.toml + editor_ui_tools.cpp 的 kEditorUiTools[]")

    # 每个都必须有 name/summary/capability/tier 且 params 是数组
    missing = []
    for entry in entries:
        for key in ("name", "summary", "capability", "tier"):
            if not isinstance(entry.get(key), str) or not entry.get(key):
                missing.append(f"{entry.get('name')}:{key}")
        if not isinstance(entry.get("params"), list):
            missing.append(f"{entry.get('name')}:params(非数组)")
        elif not entry["params"]:
            missing.append(f"{entry.get('name')}:params(空)")
    c.ok(not missing, "A4 22 个 editor_ui 工具的元数据字段齐全",
         "name/summary/capability/tier 都是非空字符串，params 是非空数组",
         "; ".join(missing[:8]) if missing else "全部齐全",
         "docs/06 工具面：元数据是 agent 自己发现工具的唯一来源")

    bad_tier = [t.get("name") for t in entries if t.get("tier") not in ("T1", "T2", "T3")]
    c.ok(not bad_tier, "A5 22 个 editor_ui 工具的 tier 都在 T1/T2/T3 内",
         "T1/T2/T3", "; ".join(map(str, bad_tier[:8])) or "全部合法")

    bad_cap = [t.get("name") for t in entries if t.get("capability") not in UI_CAPS]
    c.ok(not bad_cap, "A6 22 个 editor_ui 工具的能力位都在所授予的 8 个之内",
         "8 个能力位的子集", "; ".join(map(str, bad_cap[:8])) or "全部合法")

    # 七个 dry_run 工具：dry_run 必须 true、undo 必须 false
    by_name = {t.get("name"): t for t in entries}
    no_dry = [n for n in UI_DRY_RUN_TOOLS if by_name.get(n, {}).get("dry_run") is not True]
    c.ok(not no_dry, "A7 七个 dry_run 工具的 dry_run 都是 true",
         "/".join(UI_DRY_RUN_TOOLS), "; ".join(no_dry) or "全部 true",
         "dry_run=true 意味着它必须能预演且不许真改状态")

    undo_true = [t.get("name") for t in entries if t.get("undo") is not False]
    c.ok(not undo_true, "A8 22 个 editor_ui 工具的 undo 都是 false",
         "全部 false（界面状态不进 UndoRedo）",
         "; ".join(map(str, undo_true[:8])) or "全部 false")

    # 负向证据：直接调点分名必须走 RPC 兜底回 -32601（AGENTS §7.8 的邻居）
    ok, payload = ui.rpc.try_call("editor_ui.state.snapshot", {})
    code = None if ok else getattr(payload, "code", None)
    c.ok(not ok and code == -32601,
         "A9 直接调点分名（不经 tools.call）回 -32601",
         "-32601 method_not_found", f"ok={ok} code={code}",
         "所有工具调用都必须包在 tools.call 里")


# ---------------------------------------------------------------------------
# B dry_run 语义
# ---------------------------------------------------------------------------

def _group_b(ctx, c, ui):
    """dry_run 必须是"将会变成的样子"，且真状态一动不动。"""
    t0 = ctx.snap0.get("translate")
    target = float(t0) + 2.0 if isinstance(t0, (int, float)) else 2.0

    res = ui.call("editor_ui.snap.set", {"properties": {"translate": target}}, dry_run=True)
    c.ok(res.ok, "B1 snap.set(dry_run) 成功返回", "ok=true",
         f"[{res.code}] {res.message}")
    if not res.ok:
        return
    c.ok(res.dry_run is True, "B2 信封 dry_run 为 true", True, res.dry_run,
         "dry_run 是 tools.call 这一层的参数，信封里要回显")
    c.ok(res.get("applied") is False, "B3 dry_run 的 applied 为 false", False,
         res.get("applied"), "预演没有真的落盘，applied 必须是 false")
    c.ok(res.get("dry_run") is True, "B4 result 里也带 dry_run=true", True,
         res.get("dry_run"))
    c.ok(_near(res.get("translate"), target),
         "B5 dry_run 回包的 translate 等于请求值",
         target, res.get("translate"),
         "预演回当前值等于没预演（AGENTS §7.20 第 2 条）")
    c.ok(res.get("would_apply") is True, "B6 dry_run 回包带 would_apply=true",
         True, res.get("would_apply"),
         "请求与当前不同时必须说清'会发生变更'")

    res2, snap_after = ui.snap()
    c.ok(res2.ok and _near(snap_after.get("translate"), t0),
         "B7 dry_run 之后真实 translate 未变",
         t0, f"{snap_after.get('translate')}（独立读路径 state.snapshot）",
         "这是 dry_run 的全部意义：只算不做")

    # tool_mode.set 的 dry_run
    mode_before = ctx.mode0
    res = ui.call("editor_ui.tool_mode.set", {"name": "rotate"}, dry_run=True)
    c.ok(res.ok and res.get("applied") is False,
         "B8 tool_mode.set(dry_run) 回 applied=false", "ok 且 applied=false",
         f"ok={res.ok} applied={res.get('applied')}")
    res2, mode_after = ui.tool_mode()
    c.ok(res2.ok and mode_after == mode_before,
         "B9 dry_run 之后真实工具模式未变", mode_before,
         f"{mode_after}（独立读路径 state.snapshot.tool_mode）")

    # 内层 args.dry_run：按契约"内层只在外层没给时非法"。
    # 实现里 _resolve_dry_run 的处置是：外层为真 → 内层静默忽略；外层没给而内层为真 → invalid_params。
    # 两种现状都接受，但**绝不许真改状态**，所以这里同时断言状态没变。
    res = ui.call("editor_ui.snap.set",
                  {"properties": {"translate": target}, "dry_run": False},
                  dry_run=True)
    tolerated = (not res.ok and res.code == E_INVALID_PARAMS) or \
                (res.ok and res.get("applied") is False)
    c.ok(tolerated,
         "B10 外层 dry_run=true + 内层 args.dry_run=false：要么 -32602，要么按预演跑",
         "-32602（内层 dry_run 非法）或 ok 且 applied=false",
         f"ok={res.ok} code={res.code} applied={res.get('applied')}",
         "两种处置都可接受，但都不许真改状态")

    # 只把 dry_run 写进 args：必须被拒，且告诉调用方该放哪
    res = ui.call("editor_ui.snap.set",
                  {"properties": {"translate": target}, "dry_run": True})
    found, _ = self_heal_evidence(res)
    c.ok(not res.ok and res.code == E_INVALID_PARAMS and bool(found),
         "B11 只把 dry_run 写进 args → -32602 且提示放到外层",
         "-32602 且 data/hint 里指出正确位置",
         f"ok={res.ok} code={res.code} message={res.message!r} 证据={found}",
         "AGENTS §7.8：dry_run 属于 tools.call 这一层的参数")

    res2, snap_final = ui.snap()
    c.ok(res2.ok and _near(snap_final.get("translate"), t0),
         "B12 内层冲突的两次尝试之后真实 translate 仍未变",
         t0, snap_final.get("translate"))


# ---------------------------------------------------------------------------
# C 真执行 + applied 语义
# ---------------------------------------------------------------------------

def _group_c(ctx, c, ui):
    """真执行：applied 必须与"独立读到的真实状态"一致；幂等也算 applied。"""
    t0 = ctx.snap0.get("translate")
    target = float(t0) + 3.0 if isinstance(t0, (int, float)) else 3.0

    res = ui.call("editor_ui.snap.set", {"properties": {"translate": target}})
    c.ok(res.ok and res.get("applied") is True,
         "C1 snap.set 真执行 applied=true", "ok 且 applied=true",
         f"ok={res.ok} applied={res.get('applied')}")

    res2, snap_after = ui.snap()
    c.ok(res2.ok and _near(snap_after.get("translate"), target),
         "C2 真执行后独立读到的 translate 等于请求值", target,
         snap_after.get("translate"),
         "applied 必须拿真实状态验证，不能拿'代码执行过'代替（AGENTS §7.20）")

    res = ui.call("editor_ui.snap.set", {"properties": {"translate": target}})
    c.ok(res.ok and res.get("applied") is True,
         "C3 幂等重设同一个值 applied 仍为 true", "ok 且 applied=true",
         f"ok={res.ok} applied={res.get('applied')}",
         "契约：applied 的语义是'真实状态现在就是请求的样子'，幂等也算 true")

    # grid 走菜单项激活路径（spatial_editor/view_grid），是真机才有的行为
    g0 = ctx.snap0.get("grid")
    new_grid = (not g0) if isinstance(g0, bool) else True
    res = ui.call("editor_ui.snap.set", {"properties": {"grid": new_grid}})
    c.ok(res.ok and res.get("applied") is True,
         "C4 snap.set 翻转 grid 的 applied=true", "ok 且 applied=true",
         f"ok={res.ok} applied={res.get('applied')} message={res.message!r}",
         "grid 走命令 spatial_editor/view_grid，命令后再读一次真实状态才能说 applied")
    res2, snap_grid = ui.snap()
    c.ok(res2.ok and snap_grid.get("grid") == new_grid,
         "C5 独立读到的真实 grid 已翻转", new_grid, snap_grid.get("grid"))

    res = ui.call("editor_ui.snap.set", {"properties": {"grid": g0}})
    c.ok(res.ok and res.get("applied") is True,
         "C6 grid 翻回原值的 applied=true", "ok 且 applied=true",
         f"ok={res.ok} applied={res.get('applied')}")
    res2, snap_grid2 = ui.snap()
    c.ok(res2.ok and snap_grid2.get("grid") == g0,
         "C7 grid 已复原到初始值", g0, snap_grid2.get("grid"))

    # 收尾把 translate 也还回去（J 组会再验一次）
    res = ui.call("editor_ui.snap.set", {"properties": {"translate": t0}})
    c.ok(res.ok and res.get("applied") is True,
         "C8 把 translate 还原的 applied=true", "ok 且 applied=true",
         f"ok={res.ok} applied={res.get('applied')}")
    res2, snap_restore = ui.snap()
    c.ok(res2.ok and _near(snap_restore.get("translate"), t0),
         "C9 translate 已复原到初始值", t0, snap_restore.get("translate"))


# ---------------------------------------------------------------------------
# D 工具模式五档
# ---------------------------------------------------------------------------

def _group_d(ctx, c, ui):
    """五档全过 applied=true，且 previous/current 与真实状态一致。"""
    expected_prev = ctx.mode0
    for name in ("transform", "move", "rotate", "scale", "select"):
        res = ui.call("editor_ui.tool_mode.set", {"name": name})
        c.ok(res.ok and res.get("applied") is True,
             f"D[{name}] applied==true", "ok 且 applied=true",
             f"ok={res.ok} applied={res.get('applied')} message={res.message!r}",
             "3D 侧没有公开 setter，实现靠'找到持同一 Shortcut 的按钮发 pressed'")
        c.ok(res.get("current") == name, f"D[{name}] current=={name}", name,
             res.get("current"))
        c.ok(res.get("previous") == expected_prev,
             f"D[{name}] previous 与真实上一档一致", expected_prev,
             res.get("previous"),
             "previous 必须是切换前的真实模式，不能是请求值")
        res2, mode = ui.tool_mode()
        c.ok(res2.ok and mode == name,
             f"D[{name}] 独立读到的真实模式=={name}", name,
             f"{mode}（独立读路径 state.snapshot.tool_mode）")
        expected_prev = name

    res2, mode_final = ui.tool_mode()
    c.ok(res2.ok and mode_final == "select",
         "D5 五档跑完后真实模式=='select'", "select", mode_final)


# ---------------------------------------------------------------------------
# E 相机与缩放
# ---------------------------------------------------------------------------

def _group_e(ctx, c, ui):
    """camera.get 读到 distance；zoom 减半；camera.set 读回。"""
    res, body = ui.camera()
    viewports = body.get("viewports") if res.ok else None
    c.ok(res.ok and isinstance(viewports, list) and len(viewports) >= 1,
         "E1 camera.get 返回非空 viewports 数组", ">=1 个视口",
         f"[{res.code}] {res.message}" if not res.ok else f"{len(viewports or [])} 个")

    res, dist = ui.distance()
    c.ok(res.ok and isinstance(dist, (int, float)) and float(dist) > 0,
         "E2 camera.get 的 distance 是正数",
         ">0（distance 在 viewports[i] 里，不在顶层）", repr(dist))

    index = body.get("active_index") if isinstance(body, dict) else None
    n = len(viewports or [])
    c.ok(isinstance(index, int) and 0 <= index < n,
         "E3 active_index 在 viewports 范围内", f"0..{n - 1}", index)
    if not isinstance(dist, (int, float)) or float(dist) <= 0:
        return

    before = float(dist)
    res = ui.call("editor_ui.viewport.zoom", {"properties": {"factor": 2.0}})
    c.ok(res.ok, "E4a viewport.zoom(factor=2) 成功返回", "ok=true",
         f"[{res.code}] {res.message}")
    res2, dist2 = ui.distance()
    c.ok(res2.ok and isinstance(dist2, (int, float)) and _near(dist2, before / 2.0, 1e-3),
         "E4 zoom factor=2 后 distance 约为原来的一半",
         f"{before / 2.0:.4f}", dist2,
         "实现是 target_distance = before_distance / factor")

    res = ui.call("editor_ui.viewport.camera.set", {"properties": {"distance": 8}})
    c.ok(res.ok, "E5a camera.set(distance=8) 成功返回", "ok=true",
         f"[{res.code}] {res.message}")
    res2, dist3 = ui.distance()
    c.ok(res2.ok and isinstance(dist3, (int, float)) and _near(dist3, 8.0, 1e-3),
         "E5 camera.set distance=8 之后读回 8", 8.0, dist3,
         "注意 applied 是'值真的变了'，设成同一个值会 applied=false，所以这里不拿 applied 当断言")

    res = ui.call("editor_ui.viewport.camera.set", {"properties": {"distance": 0}})
    c.ok(not res.ok and res.code == E_INVALID_PARAMS,
         "E6 camera.set distance=0 → -32602", -32602,
         f"ok={res.ok} code={res.code} message={res.message!r}")


# ---------------------------------------------------------------------------
# F 选中
# ---------------------------------------------------------------------------

def _group_f(ctx, c, ui):
    """selection.set 的 changed/selected 与独立读路径；无选中时 focus 必须报前置条件。"""
    res, root = ui.root_handle()
    c.ok(res.ok and isinstance(root, int),
         "F1 scene.tree.get 拿到场景根句柄", "整数句柄", repr(root),
         HINT_SCENE)
    if not isinstance(root, int):
        return

    res = ui.call("editor_ui.selection.set", {"handle": [root]})
    c.ok(res.ok, "F2 selection.set([根]) 成功返回", "ok=true",
         f"[{res.code}] {res.message}")
    c.ok(res.get("changed") is True,
         "F3 selection.set([根]) 的 changed==true", True, res.get("changed"),
         "从空选中到选一个，changed 必须是 true")
    selected = res.get("selected") or []
    c.ok(isinstance(selected, list) and "/root/Main" in selected,
         "F4 selection.set 的 selected 含 /root/Main", ["/root/Main"], selected)

    res2, paths = ui.selection_paths()
    c.ok(res2.ok and "/root/Main" in paths,
         "F5 独立读路径 selection.get 也读到 /root/Main", ["/root/Main"], paths)

    res = ui.call("editor_ui.selection.set", {"handle": []})
    c.ok(res.ok and res.get("selected") == [],
         "F6 selection.set 空数组 → selected 为空", [],
         f"ok={res.ok} selected={res.get('selected')}",
         "空数组 = 清空选中（契约里专门写过）")
    res2, body = ui.selection()
    c.ok(res2.ok and (body.get("count") == 0),
         "F7 独立读路径 selection.get 的 count==0", 0,
         f"count={body.get('count')} paths={body.get('paths')}")

    res = ui.call("editor_ui.viewport.focus_selection", {})
    c.ok(not res.ok and res.code == E_PRECONDITION,
         "F8 无选中时 focus_selection → precondition_failed", -32011,
         f"ok={res.ok} code={res.code} message={res.message!r}",
         "选中集为空时不许静默对准原点")
    found, _ = self_heal_evidence(res)
    c.ok(bool(found), "F9 focus_selection 的错误 data 带 fix 类字段",
         "data 里有 fix/need/HINT 之类能照抄的东西", f"证据={found}",
         "错误必须能让 agent 自己纠回来")

    res = ui.call("editor_ui.selection.set", {"handle": root})
    c.ok(not res.ok and res.code == E_INVALID_PARAMS and bool(self_heal_evidence(res)[0]),
         "F10 selection.set 的 handle 传整数（非数组）→ -32602 且带提示",
         "-32602 且提示'要用数组'",
         f"ok={res.ok} code={res.code} message={res.message!r}",
         "handle 是数组：单个句柄也要写成 [12]，空数组 [] 表示清空")

    # F11/F12：focus=true 不能把多选重置成单选。
    # 早先的实现是"先按 mode 设置选中集，最后再 focus"，而
    # EditorInterface::edit_node() → EditorNode::push_item() → _edit_current()
    # 里有 SceneTreeDock::set_selection({current_node})，会把选中集打成一个节点。
    # 真实模型在"批量建 10 个节点再全选"这条任务上连撞两次，只能改用 mode=add 绕过。
    res = ui.call("scene.tree.get", {"depth": 2, "limit": 100})
    kids = []
    if res.ok:
        for n in (res.get("nodes") or []):
            path = str(n.get("path") or "")
            handle = n.get("handle")
            if isinstance(handle, int) and path.count("/") == 3:
                kids.append(handle)
    kids = kids[:2]
    if len(kids) < 2:
        c.warn("F11 focus=true 的多选核对被跳过", f"场景里可用的子节点不足两个：{kids}")
    else:
        res = ui.call("editor_ui.selection.set",
                      {"handle": kids, "properties": {"focus": True}})
        selected = res.get("selected") or []
        c.eq(len(selected), len(kids),
             "F11 selection.set 带 focus=true 时，多个句柄仍然全部选中",
             "focus 只影响主面板显示哪个节点，不该把选中集重置成单选")
        res2, paths = ui.selection_paths()
        c.eq(len(paths), len(kids),
             "F12 独立读路径 selection.get 也看到全部选中（不是只有一个）",
             "这条是 F11 的旁证：relu 回包可能自证，读回才是证据")


# ---------------------------------------------------------------------------
# G 主屏幕
# ---------------------------------------------------------------------------

def _group_g(ctx, c, ui):
    """主屏幕切换：changed/current 与独立快照；非法名回 not_found+available。"""
    res = ui.call("editor_ui.main_screen.switch", {"name": "Script"})
    c.ok(res.ok and res.get("changed") is True,
         "G1 main_screen.switch('Script') 的 changed==true", "ok 且 changed=true",
         f"ok={res.ok} changed={res.get('changed')} message={res.message!r}")
    c.ok(res.get("current") == "Script",
         "G2 main_screen.switch 的 current=='Script'", "Script", res.get("current"))

    res2, title = ui.screen_title()
    c.ok(res2.ok and title == "Script",
         "G3 独立快照读到 main_screen.title=='Script'", "Script", title,
         "changed 不能只是回包里的字段，必须能从 state.snapshot 读回来")

    res = ui.call("editor_ui.main_screen.switch", {"name": "NoSuchScreen"})
    c.ok(not res.ok and res.code == E_NOT_FOUND,
         "G4 非法主屏幕名 → not_found", -32007,
         f"ok={res.ok} code={res.code} message={res.message!r}")
    available = res.data.get("available")
    c.ok(isinstance(available, list) and len(available) > 0,
         "G5 非法主屏幕名的 data.available 非空",
         "至少 1 个可选屏幕名", repr(available),
         "agent 要能照着 available 直接改对")

    res = ui.call("editor_ui.main_screen.switch", {"name": "3D"})
    c.ok(res.ok and res.get("current") == "3D" and res.get("changed") is True,
         "G6 切回 3D 成功且 changed==true", "current=3D, changed=true",
         f"ok={res.ok} current={res.get('current')} changed={res.get('changed')}")


# ---------------------------------------------------------------------------
# H 命令
# ---------------------------------------------------------------------------

def _group_h(ctx, c, ui):
    """command.list 的形状与 command.run 的错误自纠。"""
    res = ui.call("editor_ui.command.list", {})
    cmds = res.get("commands") if res.ok else None
    c.ok(res.ok and isinstance(cmds, list) and len(cmds) >= 1,
         "H1 command.list 至少返回 1 条命令", ">=1 条",
         f"[{res.code}] {res.message}" if not res.ok else f"{len(cmds or [])} 条",
         "headless 下命令面板依然有命令；菜单树才是空的（menu.list）")
    if not isinstance(cmds, list):
        return
    c.ok(res.get("total") == len(cmds),
         "H2 command.list 的 total 等于数组长度", len(cmds), res.get("total"))
    bad = []
    for item in cmds:
        if not isinstance(item, dict):
            bad.append("非对象项")
            continue
        for key in ("key", "name", "has_shortcut"):
            if key not in item:
                bad.append(f"{item.get('key')}:缺 {key}")
        if not isinstance(item.get("has_shortcut"), bool):
            bad.append(f"{item.get('key')}:has_shortcut 非布尔")
    c.ok(not bad, "H3 每条命令都有 key/name/has_shortcut", "三项齐全",
         "; ".join(bad[:8]) or "全部齐全")

    res = ui.call("editor_ui.command.run", {"name": "no/such/command"})
    c.ok(not res.ok and res.code == E_NOT_FOUND,
         "H4 command.run 不存在的键 → not_found", -32007,
         f"ok={res.ok} code={res.code} message={res.message!r}")
    similar = res.data.get("similar")
    c.ok(isinstance(similar, list),
         "H5 not_found 的 data.similar 是数组（字段必须存在）", "list",
         repr(similar), "agent 要能照着 similar 直接重试")

    # 真引擎的 similar 只在"末段相同/整键包含"时才给候选（editor_ui_internal.h:761），
    # 所以拿一条真实命令键**去掉前缀**再调——这正是 LLM 猜键最常见的错法
    # （tool_move 少了 spatial_editor/）。这比"随便编个不存在的键要求非空"更贴契约，
    # 也证明了 similar 真的能指回正确的那一条。
    prefixed = [k for k in ([item.get("key") for item in cmds or []]) if isinstance(k, str) and "/" in k]
    if prefixed:
        target = prefixed[0]
        tail = target.rsplit("/", 1)[-1]
        res = ui.call("editor_ui.command.run", {"name": tail})
        got = res.data.get("similar") if not res.ok else None
        c.ok(not res.ok and res.code == E_NOT_FOUND and isinstance(got, list) and target in got,
             "H5b 记错前缀（丢掉 spatial_editor/）时 similar 指回原键",
             f"-32007 且 similar 含 {target!r}",
             f"ok={res.ok} code={res.code} similar={got!r}",
             "agent 能从 similar 里直接挑对的键重试，不必重新 list")
    else:
        c.warn("H5b 记错前缀的 similar 对照", "command.list 里没有带 / 的键，跳过")


# ---------------------------------------------------------------------------
# I 错误自纠质量
# ---------------------------------------------------------------------------

ERROR_CASES = [
    ("command.run 未知键", "editor_ui.command.run", {"name": "no/such/command"},
     E_NOT_FOUND),
    ("main_screen.switch 非法名", "editor_ui.main_screen.switch",
     {"name": "NoSuchScreen"}, E_NOT_FOUND),
    ("snap.set 未知属性", "editor_ui.snap.set", {"properties": {"bogus": 1}},
     E_INVALID_PARAMS),
    ("snap.set translate=0", "editor_ui.snap.set", {"properties": {"translate": 0}},
     E_INVALID_PARAMS),
    ("selection.set handle 非数组", "editor_ui.selection.set", {"handle": 7},
     E_INVALID_PARAMS),
    ("tool_mode.set 未知模式", "editor_ui.tool_mode.set", {"name": "bogus_mode"},
     E_INVALID_PARAMS),
]


def _group_i(ctx, c, ui):
    """至少 3 个工具的错误回包要"能照抄"：错误码对、data 里有可用信息、message 不空泛。"""
    good = 0
    for idx, (label, tool, args, expected) in enumerate(ERROR_CASES, start=1):
        res = ui.call(tool, args)
        c.ok(not res.ok and res.code == expected,
             f"I[{idx}] {label} 的错误码", expected,
             f"ok={res.ok} code={res.code} message={res.message!r}")
        found, evidence = self_heal_evidence(res)
        ok_heal = data_has_self_heal(res)
        if ok_heal:
            good += 1
        c.ok(ok_heal,
             f"I[{idx}] {label} 的 data 带可照抄信息",
             "data 里有 " + "/".join(SELF_HEAL_KEYS[:4]) + "（或等价的 allowed/supported/expected）之一",
             f"命中={found} 证据={ {k: v for k, v in list(evidence.items())[:3]} }")
        c.ok(message_is_specific(res),
             f"I[{idx}] {label} 的 message 具体",
             ">=8 字符且不是'参数非法'这类空泛文案",
             f"{res.message!r}")

    c.ok(good >= 3, "I7 至少 3 个错误回包带可照抄信息", ">=3", good)


# ---------------------------------------------------------------------------
# K 菜单执行与控件级选择
# ---------------------------------------------------------------------------

def _group_k(ctx, c, ui):
    """menu.run / control.list / control.select：headless 下菜单树为空，
    因此菜单只验 not_found 的可用标题回包；控件列表与选择验真实结构。"""
    res = ui.call("editor_ui.control.list", {"limit": 500})
    body = res.result or {}
    controls = body.get("controls") or []
    c.ok(res.ok and isinstance(controls, list),
         "K1 control.list 返回 controls 数组", "数组",
         f"[{res.code}] {res.message}" if not res.ok else type(controls).__name__)
    if not res.ok:
        return
    c.eq(body.get("count"), len(controls),
         "K2 count 与返回数组长度一致（limit 足够大时）")
    bad = [x for x in controls
           if not isinstance(x.get("name"), str) or not isinstance(x.get("type"), str)
           or "selectable" not in x]
    c.eq(bad, [], "K3 每个控件都有 name/type/selectable")

    res = ui.call("editor_ui.control.list", {
        "filter": {"selectable_only": True}, "limit": 500})
    body = res.result or {}
    sel_controls = body.get("controls") or []
    c.ok(res.ok and all(x.get("selectable") is True for x in sel_controls),
         "K4 selectable_only=true 时返回项全部可选", True,
         [x.get("name") for x in sel_controls if x.get("selectable") is not True])

    target = next((x for x in sel_controls if x.get("item_count", 0) > 0), None)
    if target is None:
        target = next((x for x in sel_controls if x.get("type") == "Tree"), None)
    c.ok(target is not None, "K5 至少找到一个可选择的控件", "有",
         [x.get("name") for x in sel_controls])
    if target is not None:
        args = {"name": target.get("name"), "item": {"index": 0}}
        if target.get("parent"):
            args["filter"] = {"under": target.get("parent")}
        res = ui.call("editor_ui.control.select", args, dry_run=True)
        c.ok(res.ok and (res.result or {}).get("would_select") is True,
             "K6 control.select dry_run 回 would_select=true", True,
             f"[{res.code}] {res.message}" if not res.ok else res.result)

    res = ui.call("editor_ui.control.select", {
        "name": "NoSuchControlP9", "item": {"index": 0}}, dry_run=True)
    c.eq(None if res.ok else res.code, E_NOT_FOUND,
         "K7 不存在的控件回 -32007")

    res = ui.call("editor_ui.menu.run", {"menu": "NoSuchMenuP9", "item": "X"})
    c.eq(None if res.ok else res.code, E_NOT_FOUND,
         "K8 不存在的菜单回 -32007")
    data = (getattr(res, "data", None) or {}) if not res.ok else {}
    c.ok(isinstance((data or {}).get("available"), list),
         "K9 失败回包带 available 标题数组", "数组",
         (data or {}).get("available"))


# ---------------------------------------------------------------------------
# J 收尾 + headless 预期
# ---------------------------------------------------------------------------

def _group_j(ctx, c, ui):
    """收尾：3D 主屏幕、清空选中、场景节点数不变；并核对 headless 下的预期行为。"""
    res = ui.call("editor_ui.main_screen.switch", {"name": "3D"})
    res2, title = ui.screen_title()
    c.ok(res2.ok and title == "3D",
         "J1 收尾在主屏幕 3D", "3D", title)

    res2 = ui.call("editor_ui.selection.set", {"handle": []})
    res3, body = ui.selection()
    c.ok(res2.ok and res3.ok and body.get("count") == 0,
         "J2 收尾选中已清空", 0,
         f"set ok={res2.ok} count={body.get('count')}")

    res3, count_now = ui.node_count()
    c.ok(res3.ok and count_now == ctx.nodes0,
         "J3 场景节点数与开始时一致（editor_ui 不该改场景）",
         ctx.nodes0, count_now,
         "界面工具只改编辑器状态，动了场景就是越界")

    res3, snap = ui.snap()
    c.ok(res3.ok and snap.get("grid") == ctx.snap0.get("grid"),
         "J4 吸附的 grid 已复原", ctx.snap0.get("grid"), snap.get("grid"))
    c.ok(res3.ok and _near(snap.get("translate"), ctx.snap0.get("translate")),
         "J5 吸附的 translate 已复原", ctx.snap0.get("translate"),
         snap.get("translate"))

    res = ui.call("editor_ui.menu.list", {})
    items = res.get("items") if res.ok else None
    c.ok(res.ok and isinstance(items, list),
         "J6 menu.list 可调用且 items 是数组（headless 下为空是预期）",
         "数组（headless 下 []）",
         f"[{res.code}] {res.message}" if not res.ok else f"{len(items or [])} 项")

    res = ui.call("editor_ui.dialog.list", {})
    c.ok(res.ok and res.get("count") == 0,
         "J7 dialog.list 的 count==0（headless 下预期）", 0,
         f"ok={res.ok} count={res.get('count')}")

    # headless 下没有绘制帧 → screenshot 必失败，这是设计行为（不是缺陷）。
    res = ui.call("editor_ui.screenshot", {})
    if res.ok:
        has_image = bool(res.get("base64") or res.get("__bin__"))
        c.ok(has_image, "J8 screenshot 要么返回图，要么 precondition_failed 且带 fix",
             "返回图（有绘制帧时）", f"ok 但没图：{sorted(res.result)}")
    else:
        found, evidence = self_heal_evidence(res)
        c.ok(res.code == E_PRECONDITION and bool(found),
             "J8 screenshot 要么返回图，要么 precondition_failed 且带 fix",
             "-32011 且 data 里带 fix/need",
             f"code={res.code} message={res.message!r} 证据={found}",
             "headless 没有绘制帧，诚实报前置条件失败是对的")


# ---------------------------------------------------------------------------
# 套件
# ---------------------------------------------------------------------------

GROUPS = [
    ("A 可见性（22 个工具 + 元数据 + dry_run/undo 声明）", _group_a),
    ("B dry_run 语义（预演不许落地）", _group_b),
    ("C 真执行 + applied 语义", _group_c),
    ("D 工具模式五档", _group_d),
    ("E 相机与缩放", _group_e),
    ("F 选中", _group_f),
    ("G 主屏幕", _group_g),
    ("H 命令", _group_h),
    ("I 错误自纠质量", _group_i),
    ("K 菜单执行与控件级选择", _group_k),
    ("J 收尾 + headless 预期", _group_j),
]


def run_contract_suite(host, port, c):
    """真引擎与假服务端跑的是**同一套断言**，差别只在服务端是谁。"""
    try:
        ws, rpc, hello = open_ui_session(host, port)
    except Exception as e:  # noqa: BLE001
        c.ok(False, "连接并完成 agent.hello", "握手成功",
             f"{type(e).__name__}: {e}", HINT_WRITE)
        return
    ui = UiSession(rpc)
    ctx = Ctx()

    def group(title, fn):
        print(f"\n-- {title} --")
        try:
            fn(ctx, c, ui)
        except Exception as e:  # noqa: BLE001 —— 单组崩溃记一条失败，不拖垮其余组
            c.ok(False, f"{title}：未抛异常", "正常返回",
                 f"{type(e).__name__}: {e}")

    try:
        _preamble(ctx, c, ui, hello)
        for title, fn in GROUPS:
            group(title, fn)
    finally:
        try:
            ws.close()
        except Exception:  # noqa: BLE001
            pass


# 负向对照：注入一种"实现做错了"的假服务端，验证对应断言确实会红。
# 键是 UIHandler 的 defects 名，值是（必须出现在失败清单里的断言名片段, 为什么）。
NEGATIVE_CONTROL_CASES = {
    "snap_applied_but_stale": (
        "C2 真执行后独立读到的 translate",
        "回 applied=true 但根本没改状态 —— 这正是 §7.20 第 2 条要防的事"),
    "snap_dry_no_would_apply": (
        "B6 dry_run 回包带 would_apply",
        "dry_run 少了 would_apply，agent 无法判断会不会变"),
    "snap_dry_echo_current": (
        "B5 dry_run 回包的 translate",
        "dry_run 回的是当前值而不是请求值 —— 预演等于没做"),
    "tool_mode_bad_previous": (
        "D[move] previous",
        "previous 回成了新值，agent 无法据此回滚"),
    "zoom_ignored": (
        "E4 zoom factor=2",
        "回包说缩放了，但真实 distance 没变"),
    "selection_clear_ignored": (
        "F6 selection.set 空数组",
        "空数组没有清空选中"),
    "screen_switch_noop": (
        "G3 独立快照",
        "回包 current 是请求值但主屏幕没真的切"),
    "command_run_internal": (
        "H4 command.run 不存在的键",
        "未知命令键回 internal_error，agent 无法自纠"),
    "command_similar_empty": (
        "H5b 记错前缀",
        "记错前缀时 similar 是空的，agent 只能重新 list 才能找到对的键"),
    "errors_without_data": (
        "command.run 未知键 的 data",
        "错误只回一句'参数非法'，没有可照抄的信息"),
    "metadata_no_flags": (
        "A7 七个 dry_run 工具的 dry_run",
        "元数据里少了 dry_run/undo 声明"),
    "metadata_no_params": (
        "A4 22 个 editor_ui 工具的元数据字段齐全",
        "params 不是数组，agent 不知道参数结构"),
    "missing_ui_tool": (
        "A3 22 个 editor_ui 工具全部可见",
        "少注册一个工具，可见性断言必须抓到"),
}


def _run_negative_controls(c):
    """对每个缺陷跑一遍完整套件，确认目标断言变红。"""
    print("\n== 负向对照（证明断言不是恒真） ==")
    for defect, (needle, why) in NEGATIVE_CONTROL_CASES.items():
        with FakeServer(handler=UIHandler(defects={defect})) as srv:
            neg = Checker(f"负向对照[{defect}]", quiet=True)
            run_contract_suite("127.0.0.1", srv.port, neg)
            if srv.error:
                c.ok(False, f"负向对照[{defect}] 的假服务端线程异常", "无异常",
                     repr(srv.error))
                continue
        failed = "\n".join(neg.failures)
        c.ok(needle in failed,
             f"负向对照[{defect}]：`{needle}` 断言确实会红",
             f"该断言失败（{why}）",
             "该断言仍然 PASS —— 说明它证明不了任何东西（恒真）",
             f"本次注入共 {len(neg.failures)} 条失败")


def run_self_test():
    c = Checker("UI 自测（假服务端）")
    with FakeServer(handler=UIHandler()) as srv:
        run_contract_suite("127.0.0.1", srv.port, c)
        if srv.error:
            c.ok(False, "假服务端线程无异常", "无异常", repr(srv.error))
        else:
            c.ok(True, "假服务端线程无异常")
    _run_negative_controls(c)
    return c.summary()


def run_against_engine(host, port):
    print(f"连真引擎 {host}:{port}（必须带 --agent-write 启动）")
    c = Checker("真引擎", real=True)
    run_contract_suite(host, port, c)
    return c.summary()


def main(argv=None):
    parser = argparse.ArgumentParser(
        description="editor_ui 工具族的集成测试（假服务端自测 / 真引擎契约）")
    parser.add_argument("--self-test", action="store_true",
                        help="用假服务端跑同一套断言（秒级，不启引擎）")
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=4141)
    args = parser.parse_args(argv)
    if args.self_test:
        return run_self_test()
    return run_against_engine(args.host, args.port)


if __name__ == "__main__":
    started = time.monotonic()
    rc = main()
    print(f"\n（耗时 {time.monotonic() - started:.1f}s）")
    sys.exit(rc)
