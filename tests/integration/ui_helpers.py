"""editor_ui 工具族的假服务端与会话助手（M4 / UI 层集成测试用）。

为什么单独一个文件、而不是把东西塞进 m3_helpers.py：

1. m3_helpers.py 里的 ``M3Handler`` 只实现 M1/M3 那 20 个工具，它的 ``_visible``
   固定按 ``ALL_WRITE_MODE_TOOLS`` 过滤，没有 editor_ui.* 的任何一条。UI 层需要
   一套自己的工具表与状态机（吸附、工具模式、相机、选中、主屏幕）。
2. 但假服务端的**骨架**（JSON-RPC 分发、握手守卫、``_ok``/``_err`` 信封、
   ``_scene`` 节点模型、``_resolve`` 句柄语义）不该复制一遍。所以这里
   ``UIHandler`` 直接继承 ``M3Handler``，只覆盖三处：``_visible``、``_tool_entry``、
   ``_tools_call``，再补 19 个 ``_tool_editor_ui_*`` 方法。

界面状态是**假的但自洽的**：``state["ui"]`` 是一个小状态机，每个写工具都
"先改状态、再按真实状态算 applied"，与 engine 侧的实现纪律一致
（AGENTS.md §7.20 第 2 条：applied 必须拿真实状态验证）。

负向对照（``defects``）放在**每一条断言对应的那条代码路径上**，
例如 ``snap_applied_but_stale`` 让假服务端"回 applied=true 但不改状态"，
于是 ``C2 真执行后独立读到的 translate == 请求值`` 必然变红。
这样"断言确实会红"是被证明过的，而不是靠读代码相信。
"""

import sys

for _s in (sys.stdout, sys.stderr):
    try:
        _s.reconfigure(encoding="utf-8")
    except (AttributeError, OSError):
        pass

from pathlib import Path  # noqa: E402

sys.path.insert(0, str(Path(__file__).resolve().parent))

from ws_client import JsonRpcClient, WSClient  # noqa: E402
from m3_helpers import (  # noqa: E402
    E_CONFIRM,
    E_INTERNAL,
    E_INVALID_PARAMS,
    E_NOT_FOUND,
    E_PRECONDITION,
    E_TOOL_NOT_VISIBLE,
    PROTOCOL_VERSION,
    TOOL_CAPABILITY,
    TOOL_DRY_RUN,
    TOOL_PARAMS,
    TOOL_TIER,
    TOOL_UNDO,
    FakeToolError,
    M3Handler,
    call_tool,
)

# specs/protocol.toml 的错误码表：-32009 是 unsupported（"当前模式不支持"）。
E_UNSUPPORTED = -32009

# ---------------------------------------------------------------------------
# 能力位与握手
# ---------------------------------------------------------------------------

# editor_ui 这一族要 8 个能力位。全授予时 hello 里 granted 应该是 8 个，
# 且 tools.list 里 editor_ui.* 是 22 个（28 个规格减 6 个危险 T3）。
UI_CAPS = [
    "editor.ui.read",
    "editor.ui.write",
    "scene.read",
    "scene.write",
    "editor.scene",
    "editor.select",
    "render.read",
    "engine.read",
]

# 全授予时应该能看到的 editor_ui 工具名（20 个）。
#
# 与 specs/tools/editor_ui.toml 的 25 条差 5 条：viewport.click_at / viewport.drag /
# viewport.gizmo_drag / viewport.box_select 与 control.press 要危险位 editor.ui.input，
# dialog.accept 要 editor.ui.dialog。没有任何启动档授予这两个位，
# 所以它们在规格里存在、在 tools.list 里不可见——这是设计（T3 危险工具），不是缺陷。
UI_TOOL_NAMES = [
    "editor_ui.state.snapshot",
    "editor_ui.screenshot",
    "editor_ui.main_screen.switch",
    "editor_ui.dock.list",
    "editor_ui.dock.toggle",
    "editor_ui.tool_mode.set",
    "editor_ui.snap.set",
    "editor_ui.viewport.camera.get",
    "editor_ui.viewport.camera.set",
    "editor_ui.viewport.focus_selection",
    "editor_ui.viewport.zoom",
    "editor_ui.selection.get",
    "editor_ui.selection.set",
    "editor_ui.selection.add",
    "editor_ui.menu.list",
    "editor_ui.menu.run",
    "editor_ui.command.list",
    "editor_ui.command.run",
    "editor_ui.dialog.list",
    "editor_ui.dialog.cancel",
    "editor_ui.control.list",
    "editor_ui.control.select",
]

# 声明了 dry_run 的 7 个（都是"改界面状态"的写工具：先预演、再真执行）。
UI_DRY_RUN_TOOLS = [
    "editor_ui.tool_mode.set",
    "editor_ui.snap.set",
    "editor_ui.viewport.camera.set",
    "editor_ui.viewport.focus_selection",
    "editor_ui.viewport.zoom",
    "editor_ui.menu.run",
    "editor_ui.control.select",
]

UI_TOOL_CAPABILITY = {
    "editor_ui.state.snapshot": "editor.ui.read",
    "editor_ui.screenshot": "render.read",
    "editor_ui.main_screen.switch": "editor.ui.write",
    "editor_ui.dock.list": "editor.ui.read",
    "editor_ui.dock.toggle": "editor.ui.write",
    "editor_ui.tool_mode.set": "editor.ui.write",
    "editor_ui.snap.set": "editor.ui.write",
    "editor_ui.viewport.camera.get": "editor.ui.read",
    "editor_ui.viewport.camera.set": "editor.ui.write",
    "editor_ui.viewport.focus_selection": "editor.ui.write",
    "editor_ui.viewport.zoom": "editor.ui.write",
    "editor_ui.selection.get": "editor.ui.read",
    "editor_ui.selection.set": "editor.select",
    "editor_ui.selection.add": "editor.select",
    "editor_ui.menu.list": "editor.ui.read",
    "editor_ui.menu.run": "editor.ui.write",
    "editor_ui.command.list": "editor.ui.read",
    "editor_ui.command.run": "editor.ui.write",
    "editor_ui.dialog.list": "editor.ui.read",
    "editor_ui.dialog.cancel": "editor.ui.write",
    "editor_ui.control.list": "editor.ui.read",
    "editor_ui.control.select": "editor.ui.write",
}

UI_TOOL_TIER = {
    "editor_ui.state.snapshot": "T1",
    "editor_ui.screenshot": "T1",
    "editor_ui.main_screen.switch": "T2",
    "editor_ui.dock.list": "T1",
    "editor_ui.dock.toggle": "T2",
    "editor_ui.tool_mode.set": "T2",
    "editor_ui.snap.set": "T2",
    "editor_ui.viewport.camera.get": "T1",
    "editor_ui.viewport.camera.set": "T2",
    "editor_ui.viewport.focus_selection": "T2",
    "editor_ui.viewport.zoom": "T2",
    "editor_ui.selection.get": "T1",
    "editor_ui.selection.set": "T2",
    "editor_ui.selection.add": "T2",
    "editor_ui.menu.list": "T1",
    "editor_ui.menu.run": "T2",
    "editor_ui.command.list": "T1",
    "editor_ui.command.run": "T2",
    "editor_ui.dialog.list": "T1",
    "editor_ui.dialog.cancel": "T2",
    "editor_ui.control.list": "T1",
    "editor_ui.control.select": "T2",
}


def _param(name, ptype, required, description, **extra):
    """参数项（与 m3_helpers 的 _p 同形，独立一份避免跨模块 import 私有名）。"""
    item = {"name": name, "type": ptype, "required": required,
            "description": description}
    item.update(extra)
    return item


_F = _param("filter", "object", False, "过滤条件；sections 可取 main_screen/docks/tool_mode/snap/viewports/selection/dialogs/dirty")
_P = _param("properties", "object", True, "要设置的属性表")

UI_TOOL_PARAMS = {
    "editor_ui.state.snapshot": [_F, _param("depth", "integer", False, "返回深度", default=1, minimum=1, maximum=4)],
    "editor_ui.screenshot": [_P, _param("timeout_ms", "integer", False, "超时毫秒")],
    "editor_ui.main_screen.switch": [
        _param("name", "string", True, "主屏幕：3D / 2D / Script / Game / Asset Store"),
        _P, _param("timeout_ms", "integer", False, "超时毫秒")],
    "editor_ui.dock.list": [_F, _param("limit", "integer", False, "最多返回几项")],
    "editor_ui.dock.toggle": [
        _param("name", "string", True, "停靠面板名"), _P,
        _param("timeout_ms", "integer", False, "超时毫秒")],
    "editor_ui.tool_mode.set": [
        _param("name", "string", True, "工具模式：select/move/rotate/scale/transform", enum=[
            "select", "move", "rotate", "scale", "transform", "list_select", "ruler",
            "lock", "unlock", "group", "ungroup"]),
        _F],
    "editor_ui.snap.set": [
        _param("properties", "object", True, "吸附属性：enabled/translate/rotate/scale/vertex/local_coords/grid"),
        _F],
    "editor_ui.viewport.camera.get": [_F],
    "editor_ui.viewport.camera.set": [
        _param("properties", "object", True, "相机属性：position/x_rotation/y_rotation/distance/orthogonal/fov/zoom"),
        _F],
    "editor_ui.viewport.focus_selection": [_F],
    "editor_ui.viewport.zoom": [
        _param("properties", "object", True, "factor 或 delta（二选一），可带 anchor"),
        _F],
    "editor_ui.selection.get": [_param("properties", "object", False, "预留")],
    "editor_ui.selection.set": [
        _param("handle", "array", True, "句柄数组；空数组 = 清空选中"),
        _param("properties", "object", False, "预留"),
        _param("limit", "integer", False, "最多设置几个")],
    "editor_ui.selection.add": [
        _param("handle", "array", True, "要追加的句柄数组"),
        _param("limit", "integer", False, "上限")],
    "editor_ui.menu.list": [_F, _param("depth", "integer", False, "菜单深度"),
                            _param("limit", "integer", False, "最多返回几项")],
    "editor_ui.menu.run": [
        _param("menu", "string", True, "菜单标题，如 File/Project"),
        _param("item", "string", False, "菜单项文字，可写 File/Save Scene 路径"),
        _param("item_id", "integer", False, "菜单项 id"),
        _param("index", "integer", False, "菜单项下标"),
        _param("allow_risk", "boolean", False, "允许执行会弹对话框的菜单项")],
    "editor_ui.control.list": [
        _F, _param("limit", "integer", False, "最多返回几个控件")],
    "editor_ui.control.select": [
        _param("name", "string", True, "控件名或显示文字"),
        _F,
        _param("item", "object", True, "{index} 或 {text}，Tree 可带 column")],
    "editor_ui.command.list": [_F, _param("limit", "integer", False, "最多返回几条")],
    "editor_ui.command.run": [
        _param("name", "string", True, "命令键（command.list 的 key）"), _P,
        _param("timeout_ms", "integer", False, "超时毫秒"),
        _param("confirm", "boolean", False, "破坏性命令的二次确认")],
    "editor_ui.dialog.list": [_F, _param("limit", "integer", False, "最多返回几条")],
    "editor_ui.dialog.cancel": [_param("name", "string", False, "对话框名"),
                                _P, _param("timeout_ms", "integer", False, "超时毫秒")],
}

UI_TOOL_UNDO = {}  # editor_ui 这 19 个都不走 UndoRedo（界面状态不是场景状态）

# 合并表：M3Handler 的 20 个 + editor_ui 的 19 个 = 39。真机全授予时应该看到 33 个
# （20 个里有 6 个要 resource.write / fs.write 等未授予位），所以 39 只用于假服务端。
MERGED_CAPABILITY = dict(TOOL_CAPABILITY)
MERGED_CAPABILITY.update(UI_TOOL_CAPABILITY)
MERGED_TIER = dict(TOOL_TIER)
MERGED_TIER.update(UI_TOOL_TIER)
MERGED_DRY_RUN = dict(TOOL_DRY_RUN)
MERGED_DRY_RUN.update({n: (n in UI_DRY_RUN_TOOLS) for n in UI_TOOL_NAMES})
MERGED_UNDO = dict(TOOL_UNDO)
MERGED_UNDO.update({n: False for n in UI_TOOL_NAMES})
MERGED_PARAMS = dict(TOOL_PARAMS)
MERGED_PARAMS.update(UI_TOOL_PARAMS)
MERGED_TOOLS = list(TOOL_CAPABILITY) + list(UI_TOOL_NAMES)


def hello_params(caps=None, client="dsh-ui-tests"):
    """agent.hello 的参数（照 specs/protocol.toml 的嵌套写法）。

    任务书给的形状是 ``client: {name, version}``；dispatch 侧的 hello 不校验
    未知参数，所以嵌套与扁平的 client_name 两种写法实机都收。
    """
    return {
        "protocol_version": str(PROTOCOL_VERSION),
        "client": {"name": client, "version": "0.1.0"},
        "requested_capabilities": list(caps if caps is not None else UI_CAPS),
        "token": "dev",
    }


def open_ui_session(host, port, caps=None, timeout=15.0):
    """连上真引擎并握手，返回 (ws, rpc, hello)。"""
    ws = WSClient(host, port, timeout=timeout)
    ws.connect()
    rpc = JsonRpcClient(ws, default_timeout_ms=30000)
    hello = rpc.call("agent.hello", hello_params(caps))
    return ws, rpc, hello


# ---------------------------------------------------------------------------
# 假界面状态模型
# ---------------------------------------------------------------------------

SCREEN_TITLES = ["3D", "2D", "Script", "Game", "Asset Store"]
SCREEN_KEYS = {"3D": "3d", "2D": "2d", "Script": "script",
               "Game": "game", "Asset Store": "asset_store"}

UI_SNAP_KEYS = ["enabled", "translate", "rotate", "scale",
                "vertex", "local_coords", "grid"]

# 3D 工具模式的五档（真机可切）+ 规格里有但当前界面不支持的键
UI_TOOL_MODES = ["transform", "move", "rotate", "scale", "select"]
UI_TOOL_MODES_OTHER = ["list_select", "ruler", "lock", "unlock", "group", "ungroup"]

UI_COMMANDS = [
    {"key": "spatial_editor/tool_select", "name": "选择模式", "shortcut": "Q",
     "has_shortcut": True},
    {"key": "spatial_editor/tool_move", "name": "移动模式", "shortcut": "W",
     "has_shortcut": True},
    {"key": "spatial_editor/tool_rotate", "name": "旋转模式", "shortcut": "E",
     "has_shortcut": True},
    {"key": "spatial_editor/tool_scale", "name": "缩放模式", "shortcut": "R",
     "has_shortcut": True},
    {"key": "spatial_editor/tool_transform", "name": "变换模式", "shortcut": "",
     "has_shortcut": False},
    {"key": "spatial_editor/view_grid", "name": "切换网格", "shortcut": "",
     "has_shortcut": False},
    {"key": "editor/save_scene", "name": "保存场景", "shortcut": "Ctrl+S",
     "has_shortcut": True},
]

UI_DOCKS = [
    {"name": "Scene", "visible": True, "area": "left"},
    {"name": "Inspector", "visible": True, "area": "right"},
    {"name": "FileSystem", "visible": True, "area": "bottom"},
]


def ui_state(state):
    """惰性初始化界面状态（每个连接一份，存在假服务端的 state 里）。"""
    if "ui" not in state:
        state["ui"] = {
            "snap": {"enabled": True, "translate": 1.5, "rotate": 45.0,
                     "scale": 1.0, "vertex": False, "local_coords": False,
                     "grid": True},
            "tool_mode": "select",
            "distance": 4.0,
            "selection": [],          # 选中的句柄（整数）
            "selection_paths": [],    # 对应的逻辑路径
            "screen": "3D",
            "commands": [dict(c) for c in UI_COMMANDS],
            "docks": [dict(d) for d in UI_DOCKS],
            "controls": [
                {"name": "SceneTree", "label": "Scene", "type": "Tree",
                 "visible": True, "selectable": True, "parent": "Scene",
                 "columns": 1, "item_count": 1, "selected": 0},
                {"name": "InspectorTree", "label": "Inspector", "type": "Tree",
                 "visible": True, "selectable": True, "parent": "Inspector",
                 "columns": 2, "item_count": 0, "selected": -1},
            ],
        }
    return state["ui"]


def _approx(a, b, tol=1e-6):
    """浮点近似相等（对应引擎侧的 Math::is_equal_approx 用法）。"""
    if isinstance(a, bool) or isinstance(b, bool):
        return a == b
    if isinstance(a, (int, float)) and isinstance(b, (int, float)):
        return abs(float(a) - float(b)) <= tol * max(1.0, abs(float(a)), abs(float(b)))
    return a == b


def _similar_command_keys(needle, keys, limit=8):
    """与真引擎 `_similar_commands`（editor_ui_internal.h:761）同语义的候选生成。

    两轮：先比"末段完全相同"（容忍丢掉 spatial_editor/ 这类前缀——LLM 猜命令键
    最常见的错就是这个），再比"整键包含"。**没有**"凑数兜底"：引擎对完全
    不相干的键就回空数组，假服务端也必须回空数组，否则断言会在真机上红。
    """
    if not isinstance(needle, str):
        return []
    lower = needle.strip().lower()
    trimmed = lower
    for prefix in ("spatial_editor/", "canvas_item_editor/"):
        if trimmed.startswith(prefix):
            trimmed = trimmed[len(prefix):]
    out = []
    for key in keys:
        if key.rsplit("/", 1)[-1].lower() == trimmed:
            out.append(key)
    if lower:
        for key in keys:
            if lower in key.lower() and key not in out:
                out.append(key)
    return out[:limit]


def _screen_title(name):
    """把用户给的主屏幕名归一成标题（支持大小写与 key 形式）。"""
    if not isinstance(name, str):
        return None
    raw = name.strip()
    low = raw.lower()
    for title, key in SCREEN_KEYS.items():
        if low == title.lower() or low == key:
            return title
    # 真机允许 "3d" 前缀（例如 "3D" 之外的 "3D 视图"），这里只做 key 前缀匹配
    for title, key in SCREEN_KEYS.items():
        if key.startswith(low) and low:
            return title
    return None


# ---------------------------------------------------------------------------
# 假服务端：UIHandler
# ---------------------------------------------------------------------------

def _check_inner_dry_run(args, dry_run):
    """内层 args.dry_run 的处置（与 engine 的 _resolve_dry_run 同语义）。

    - 外层 dry_run=true  → 内层被忽略，按预演跑（不报错）；
    - 外层没给、内层 true → invalid_params，明确告诉调用方 dry_run 该放哪；
    - 外层 false 而内层 false → 没有冲突，忽略。
    """
    if not isinstance(args, dict) or "dry_run" not in args:
        return
    inner = bool(args.get("dry_run"))
    if dry_run:
        return  # 外层优先，内层静默忽略
    if inner:
        raise FakeToolError(
            E_INVALID_PARAMS,
            "dry_run 必须放在 tools.call 的外层，不能只写在 args 里",
            data={
                "param": "dry_run",
                "hint": '把 dry_run 放到 tools.call 外层：{"name": ..., "args": {...}, "dry_run": true}',
                "note": "args 里的 dry_run 会被参数校验当成未知参数",
            })


class UIHandler(M3Handler):
    """能模拟 editor_ui 这一族的假服务端。

    ``defects`` 是本文件的核心设施：每个缺陷都对应 test_ui.py 里的一条负向对照，
    让某条断言在"实现做错了"时确实变红。
    """

    def __init__(self, defects=()):
        super().__init__(defects)
        self.ui_calls = 0

    # -- 元信息覆盖 --------------------------------------------------------

    def _visible(self, state):
        granted = state.get("granted") or []
        names = [n for n in MERGED_TOOLS if MERGED_CAPABILITY[n] in granted]
        if "missing_ui_tool" in self.defects:
            # 负向对照：少注册一个 UI 工具（可见性断言必须抓到）。
            names = [n for n in names if n != "editor_ui.snap.set"]
        return names

    def _tool_entry(self, name):
        entry = {
            "name": name,
            "summary": self._summary(name),
            "capability": MERGED_CAPABILITY[name],
            "tier": MERGED_TIER[name],
            "params": [dict(p) for p in MERGED_PARAMS.get(name, [])],
            "undo": MERGED_UNDO.get(name, False),
            "dry_run": MERGED_DRY_RUN.get(name, False),
            "async": False,
        }
        if "metadata_no_flags" in self.defects:
            entry.pop("dry_run", None)
            entry.pop("undo", None)
        if "metadata_no_params" in self.defects:
            entry["params"] = None
        return entry

    @staticmethod
    def _summary(name):
        tag = name.split(".")[-1]
        return f"{tag}：模拟用的摘要（editor_ui 假服务端）"

    def _tools_call(self, rid, params, state):
        # 与 M3Handler._tools_call 同流程，只是换成合并后的工具表，
        # 并且对 editor_ui 这一族额外做"内层 dry_run"的处置。
        name = params.get("name")
        args = params.get("args") or {}
        dry_run = bool(params.get("dry_run", False))
        if not isinstance(name, str):
            raise FakeToolError(E_INVALID_PARAMS, "缺少工具名 name",
                                data={"param": "name"})
        if not isinstance(args, dict):
            raise FakeToolError(E_INVALID_PARAMS, "args 必须是对象",
                                data={"param": "args", "got": type(args).__name__})
        if name not in MERGED_CAPABILITY or name not in self._visible(state):
            raise FakeToolError(E_TOOL_NOT_VISIBLE,
                                f"工具不存在或当前会话不可见：{name}",
                                hint="调 tools.list 看可用工具", data={"name": name})
        if dry_run and not MERGED_DRY_RUN.get(name, False):
            raise FakeToolError(
                E_INVALID_PARAMS,
                f"{name} 不支持 dry_run（它没有可预演的副作用）",
                data={"param": "dry_run", "tool": name})
        if name.startswith("editor_ui."):
            _check_inner_dry_run(args, dry_run)
            self.ui_calls += 1
        handler = getattr(self, "_tool_" + name.replace(".", "_"), None)
        if handler is None:
            raise FakeToolError(E_TOOL_NOT_VISIBLE, f"假服务端未实现：{name}",
                                data={"name": name})
        return handler(rid, args, state, dry_run)

    def _err(self, rid, err):
        """错误回包。errors_without_data 用来验证 I 组（错误自纠质量）不是恒真。"""
        if "errors_without_data" in self.defects:
            return {"jsonrpc": "2.0", "id": rid,
                    "error": {"code": err.code, "message": "参数非法"}}
        return super()._err(rid, err)

    # -- 工具：读 ----------------------------------------------------------

    def _tool_editor_ui_state_snapshot(self, rid, args, state, dry_run):
        sections = self._sections(args)
        body = self.ui_snapshot(state)
        if sections:
            body = {k: v for k, v in body.items() if k in sections}
        return self._ok(rid, body)

    @staticmethod
    def _sections(args):
        flt = args.get("filter")
        if flt is None:
            return None
        if not isinstance(flt, dict):
            raise FakeToolError(E_INVALID_PARAMS, "filter 必须是对象",
                                data={"param": "filter", "got": type(flt).__name__})
        secs = flt.get("sections")
        if secs is None:
            return None
        valid = ["main_screen", "docks", "tool_mode", "snap", "viewports",
                 "selection", "dialogs", "dirty"]
        if not isinstance(secs, list) or not all(isinstance(s, str) for s in secs):
            raise FakeToolError(E_INVALID_PARAMS, "sections 必须是字符串数组",
                                data={"param": "filter.sections",
                                      "available": valid})
        bad = [s for s in secs if s not in valid]
        if bad:
            raise FakeToolError(
                E_INVALID_PARAMS, f"sections 里有无效段：{bad[0]}",
                data={"param": "filter.sections", "invalid": bad[0],
                      "available": valid,
                      "fix": "把 sections 改成上面 available 里的名字组合"})
        return secs

    def ui_snapshot(self, state):
        ui = ui_state(state)
        nodes = self._scene(state)
        viewport = {
            "viewport_index": 0, "position": {"x": 0.0, "y": 2.0, "z": 4.0},
            "x_rotation": -20.0, "y_rotation": 0.0, "distance": ui["distance"],
            "orthogonal": False, "fov": 75.0, "znear": 0.05, "zfar": 4000.0,
            "viewport_size": [1280, 720],
        }
        selected = list(ui["selection"])
        return {
            "main_screen": {"title": ui["screen"],
                            "key": SCREEN_KEYS.get(ui["screen"], "unknown"),
                            "index": SCREEN_TITLES.index(ui["screen"])},
            "docks": [dict(d) for d in ui["docks"]],
            "tool_mode": {"space": "3d", "current": ui["tool_mode"]},
            "snap": dict(ui["snap"]),
            "viewports": [viewport],
            "active_index": 0,
            "viewport_size": [1280, 720],
            "selection": {
                "handles": selected,
                "paths": [self._logical(state, h) for h in selected],
                "types": [nodes[h]["type"] for h in selected if h in nodes],
                "count": len(selected),
                "top_handles": selected[:1],
            },
            "dialogs": {"count": 0, "open": []},
            "dirty": {"has_unsaved": False, "unsaved_scenes": []},
        }

    def _tool_editor_ui_viewport_camera_get(self, rid, args, state, dry_run):
        snap = self.ui_snapshot(state)
        return self._ok(rid, {"viewports": snap["viewports"],
                              "active_index": snap["active_index"],
                              "viewport_size": snap["viewport_size"]})

    def _tool_editor_ui_selection_get(self, rid, args, state, dry_run):
        ui = ui_state(state)
        nodes = self._scene(state)
        selected = list(ui["selection"])
        return self._ok(rid, {
            "handles": selected,
            "paths": [self._logical(state, h) for h in selected],
            "types": [nodes[h]["type"] for h in selected if h in nodes],
            "count": len(selected),
            "top_handles": selected[:1],
        })

    def _tool_editor_ui_dock_list(self, rid, args, state, dry_run):
        ui = ui_state(state)
        return self._ok(rid, {"docks": [dict(d) for d in ui["docks"]],
                              "total": len(ui["docks"]), "truncated": False})

    def _tool_editor_ui_menu_list(self, rid, args, state, dry_run):
        # headless 下菜单树没有可枚举的项（没有绘制帧、菜单没实例化）——设计行为。
        return self._ok(rid, {"menus": [], "items": [], "truncated": False})

    def _tool_editor_ui_menu_run(self, rid, args, state, dry_run):
        # 假服务端没有真实 MenuBar；按 headless 的现状诚实回 not_found。
        menu = args.get("menu")
        if not isinstance(menu, str) or not menu.strip():
            raise FakeToolError(E_INVALID_PARAMS, "menu 必须是非空字符串",
                                data={"param": "menu"})
        raise FakeToolError(E_NOT_FOUND, f"没有名为 {menu!r} 的菜单",
                            data={"menu": menu, "available": []})

    def _tool_editor_ui_control_list(self, rid, args, state, dry_run):
        ui = ui_state(state)
        flt = args.get("filter") or {}
        if not isinstance(flt, dict):
            raise FakeToolError(E_INVALID_PARAMS, "filter 必须是对象",
                                data={"param": "filter"})
        under = str(flt.get("under") or "").lower()
        type_filter = str(flt.get("type") or "")
        text_filter = str(flt.get("text_contains") or "").lower()
        visible_only = bool(flt.get("visible_only", True))
        selectable_only = bool(flt.get("selectable_only", False))
        limit = int(args.get("limit", 300))
        rows = []
        for c in ui["controls"]:
            if visible_only and not c.get("visible"):
                continue
            if type_filter and c.get("type") != type_filter:
                continue
            if selectable_only and not c.get("selectable"):
                continue
            if under and under not in str(c.get("parent", "")).lower():
                continue
            if text_filter and text_filter not in str(c.get("label", "")).lower():
                continue
            rows.append({k: v for k, v in c.items() if k != "selected"})
        total = len(rows)
        rows = rows[:max(0, limit)]
        return self._ok(rid, {"controls": rows, "count": total,
                              "truncated": total > len(rows)})

    def _tool_editor_ui_control_select(self, rid, args, state, dry_run):
        ui = ui_state(state)
        name = args.get("name")
        if not isinstance(name, str) or not name.strip():
            raise FakeToolError(E_INVALID_PARAMS, "name 必须是非空字符串",
                                data={"param": "name"})
        item = args.get("item")
        if not isinstance(item, dict):
            raise FakeToolError(E_INVALID_PARAMS, "item 必须是对象",
                                data={"param": "item"})
        matches = [c for c in ui["controls"]
                   if c["name"].lower() == name.strip().lower()
                   or c["label"].lower() == name.strip().lower()]
        if not matches:
            raise FakeToolError(E_NOT_FOUND, f"没有控件 {name!r}",
                                data={"name": name,
                                      "available": [c["name"] for c in ui["controls"]]})
        target = matches[0]
        count = int(target.get("item_count", 0))
        index = -1
        if "index" in item:
            index = int(item["index"])
        elif "text" in item:
            index = 0 if count > 0 else -1
        if index < 0 or index >= count:
            raise FakeToolError(E_NOT_FOUND, "条目不存在",
                                data={"item": item, "item_count": count})
        if dry_run:
            return self._ok(rid, {"control": target["name"], "type": target["type"],
                                  "index": index, "text": target["label"],
                                  "would_select": True})
        target["selected"] = index
        return self._ok(rid, {"control": target["name"], "type": target["type"],
                              "index": index, "text": target["label"],
                              "selected": True})

    def _tool_editor_ui_command_list(self, rid, args, state, dry_run):
        ui = ui_state(state)
        if not ui["commands"]:
            raise FakeToolError(E_PRECONDITION, "命令面板里没有任何命令",
                                data={"fix": "先打开一个场景，编辑器才会注册命令"})
        limit = args.get("limit")
        cmds = [dict(c) for c in ui["commands"]]
        truncated = False
        if isinstance(limit, int) and not isinstance(limit, bool) and limit > 0:
            truncated = len(cmds) > limit
            cmds = cmds[:limit]
        return self._ok(rid, {"commands": cmds, "total": len(ui["commands"]),
                              "truncated": truncated})

    def _tool_editor_ui_dialog_list(self, rid, args, state, dry_run):
        return self._ok(rid, {"dialogs": [], "count": 0, "blocking_hint": None,
                              "truncated": False})

    def _tool_editor_ui_screenshot(self, rid, args, state, dry_run):
        # headless 下没有绘制帧，取不到图 —— precondition_failed 是设计行为。
        raise FakeToolError(
            E_PRECONDITION, "headless 下没有绘制帧，无法截图",
            data={"fix": "去掉 --headless 重跑，或改用 editor_ui.state.snapshot 读界面状态",
                  "need": "drawn_frame"})

    # -- 工具：吸附 --------------------------------------------------------

    def _tool_editor_ui_snap_set(self, rid, args, state, dry_run):
        ui = ui_state(state)
        props = args.get("properties")
        if not isinstance(props, dict) or not props:
            raise FakeToolError(
                E_INVALID_PARAMS, "properties 必填且至少一项",
                data={"param": "properties", "allowed": list(UI_SNAP_KEYS),
                      "fix": '{"properties": {"translate": 0.5}}'})
        unknown = [k for k in props if k not in UI_SNAP_KEYS]
        if unknown:
            raise FakeToolError(
                E_INVALID_PARAMS, f"吸附属性 {unknown[0]} 不被接受",
                data={"property": unknown[0], "allowed": list(UI_SNAP_KEYS),
                      "fix": "只能在这些属性里选：" + "/".join(UI_SNAP_KEYS)})
        for key in ("translate", "rotate", "scale"):
            if key in props:
                value = props[key]
                if isinstance(value, bool) or not isinstance(value, (int, float)):
                    raise FakeToolError(E_INVALID_PARAMS, f"{key} 必须是数字",
                                        data={"property": key, "expected": "number",
                                              "got": type(value).__name__})
                if float(value) <= 0:
                    raise FakeToolError(
                        E_INVALID_PARAMS, f"{key} 必须大于 0，收到 {value}",
                        data={"property": key, "expected": "> 0", "got": value,
                              "hint": f'{{"properties": {{"{key}": 1.0}}}}'})
        current = dict(ui["snap"])
        after = dict(current)
        after.update({k: props[k] for k in props})
        would_apply = any(not _approx(after[k], current[k]) for k in props)

        if dry_run:
            body = dict(after)
            body["applied"] = False
            body["dry_run"] = True
            if would_apply and "snap_dry_no_would_apply" not in self.defects:
                body["would_apply"] = True
            if "snap_dry_echo_current" in self.defects:
                body.update({k: current[k] for k in props})
            return self._ok(rid, body, dry_run=True)

        # 真执行：先改状态，再拿改后的真实状态逐项比对算 applied（§7.20）
        if "snap_applied_but_stale" not in self.defects:
            ui["snap"].update({k: props[k] for k in props})
        real = dict(ui["snap"])
        applied = all(_approx(real[k], props[k]) for k in props)
        body = dict(real)
        body["applied"] = applied
        body["dry_run"] = False
        warnings = []
        if "vertex" in props:
            warnings.append("vertex 吸附没有公开开关，已忽略")
        if warnings:
            body["warnings"] = warnings
        return self._ok(rid, body)

    # -- 工具：工具模式 ----------------------------------------------------

    def _tool_editor_ui_tool_mode_set(self, rid, args, state, dry_run):
        ui = ui_state(state)
        name = args.get("name")
        if not isinstance(name, str) or not name.strip():
            raise FakeToolError(E_INVALID_PARAMS, "缺少 name（工具模式名）",
                                data={"param": "name",
                                      "supported": list(UI_TOOL_MODES),
                                      "fix": '{"name": "move"}'})
        key = name.strip().lower()
        if key not in UI_TOOL_MODES:
            if key in UI_TOOL_MODES_OTHER:
                raise FakeToolError(
                    E_UNSUPPORTED,
                    f"{name} 在 3D 主屏幕不可用（不在命令面板里）",
                    data={"space": "3d", "supported": list(UI_TOOL_MODES),
                          "fix": "先 main_screen.switch 到对应界面，或改用 supported 里的值"})
            raise FakeToolError(
                E_INVALID_PARAMS, f"未知工具模式：{name}",
                data={"supported": list(UI_TOOL_MODES),
                      "fix": "values: " + "/".join(UI_TOOL_MODES)})

        previous = ui["tool_mode"]
        if dry_run:
            return self._ok(rid, {"space": "3d", "previous": previous,
                                  "current": key, "applied": False,
                                  "dry_run": True}, dry_run=True)
        ui["tool_mode"] = key
        real = ui["tool_mode"]
        previous_out = key if "tool_mode_bad_previous" in self.defects else previous
        return self._ok(rid, {"space": "3d", "previous": previous_out,
                              "current": real, "applied": _approx(real, key)})

    # -- 工具：相机 --------------------------------------------------------

    def _tool_editor_ui_viewport_camera_set(self, rid, args, state, dry_run):
        ui = ui_state(state)
        props = args.get("properties")
        if not isinstance(props, dict) or not props:
            raise FakeToolError(
                E_INVALID_PARAMS, "properties 必填且至少一项",
                data={"param": "properties",
                      "allowed": ["position", "x_rotation", "y_rotation",
                                  "distance", "orthogonal", "fov", "zoom"],
                      "fix": '{"properties": {"distance": 8}}'})
        allowed = ["position", "x_rotation", "y_rotation", "distance",
                   "orthogonal", "fov", "zoom"]
        unknown = [k for k in props if k not in allowed]
        if unknown:
            raise FakeToolError(E_INVALID_PARAMS, f"相机属性 {unknown[0]} 不被接受",
                                data={"property": unknown[0], "allowed": allowed})
        if "zoom" in props:
            raise FakeToolError(
                E_UNSUPPORTED, "zoom 属性走 editor_ui.viewport.zoom，不能混在 camera.set 里",
                data={"fix": '{"name": "editor_ui.viewport.zoom", "args": {"properties": {"factor": 2.0}}}'})
        if "distance" in props:
            value = props["distance"]
            if isinstance(value, bool) or not isinstance(value, (int, float)) or float(value) <= 0:
                raise FakeToolError(
                    E_INVALID_PARAMS, f"distance 必须大于 0，收到 {value}",
                    data={"property": "distance", "expected": "> 0", "got": value,
                          "hint": '{"properties": {"distance": 8}}'})
        before = {"distance": ui["distance"]}
        after = dict(before)
        if "distance" in props:
            after["distance"] = float(props["distance"])
        applied = (not dry_run) and (not _approx(before["distance"], after["distance"]))
        if not dry_run:
            ui["distance"] = after["distance"]
        return self._ok(rid, {"before": before, "after": after, "applied": applied},
                        dry_run=dry_run)

    def _tool_editor_ui_viewport_zoom(self, rid, args, state, dry_run):
        ui = ui_state(state)
        props = args.get("properties")
        if not isinstance(props, dict) or not props:
            raise FakeToolError(E_INVALID_PARAMS, "properties 必填且至少一项",
                                data={"param": "properties",
                                      "fix": '{"properties": {"factor": 2.0}}'})
        has_factor = "factor" in props
        has_delta = "delta" in props
        if has_factor == has_delta:
            raise FakeToolError(
                E_INVALID_PARAMS, "factor 与 delta 必须二选一（不能都给、也不能都不给）",
                data={"param": "properties",
                      "fix": '{"properties": {"factor": 2.0}}'})
        before = float(ui["distance"])
        if has_factor:
            factor = props["factor"]
            if isinstance(factor, bool) or not isinstance(factor, (int, float)) or float(factor) <= 0:
                raise FakeToolError(E_INVALID_PARAMS, f"factor 必须大于 0，收到 {factor}",
                                    data={"property": "factor", "expected": "> 0",
                                          "got": factor,
                                          "hint": '{"properties": {"factor": 2.0}}'})
            after = before / float(factor)
        else:
            delta = props["delta"]
            if isinstance(delta, bool) or not isinstance(delta, (int, float)):
                raise FakeToolError(E_INVALID_PARAMS, "delta 必须是数字",
                                    data={"property": "delta", "expected": "number",
                                          "got": type(delta).__name__})
            after = before + float(delta)
        clamped = False
        if after < 0.05:
            after, clamped = 0.05, True
        elif after > 4000.0:
            after, clamped = 4000.0, True
        if not dry_run and "zoom_ignored" not in self.defects:
            ui["distance"] = after
        body = {"before": before, "after": after, "clamped": clamped}
        if dry_run:
            body["would_be_distance"] = after
            body["after"] = before
        return self._ok(rid, body, dry_run=dry_run)

    def _tool_editor_ui_viewport_focus_selection(self, rid, args, state, dry_run):
        ui = ui_state(state)
        if not ui["selection"]:
            raise FakeToolError(
                E_PRECONDITION, "当前没有选中任何节点，无法聚焦选中项",
                data={"fix": "先 editor_ui.selection.set 选中一个节点，再 focus_selection",
                      "need": "selection"})
        cam = {"distance": ui["distance"], "position": {"x": 0.0, "y": 2.0, "z": 4.0}}
        if dry_run:
            return self._ok(rid, {"focused": False, "dry_run": True,
                                  "target_aabb": {"position": {"x": 0.0, "y": 0.0, "z": 0.0},
                                                  "size": {"x": 1.0, "y": 1.0, "z": 1.0}},
                                  "viewport_index": 0, "camera_after": cam},
                            dry_run=True)
        return self._ok(rid, {"focused": True,
                              "target_aabb": {"position": {"x": 0.0, "y": 0.0, "z": 0.0},
                                              "size": {"x": 1.0, "y": 1.0, "z": 1.0}},
                              "viewport_index": 0, "camera_after": cam})

    # -- 工具：选中 --------------------------------------------------------

    def _tool_editor_ui_selection_set(self, rid, args, state, dry_run):
        ui = ui_state(state)
        handles = args.get("handle")
        if not isinstance(handles, list):
            raise FakeToolError(
                E_INVALID_PARAMS, "handle 必须是数组（单个句柄也要用 [12] 包起来）",
                data={"param": "handle", "expected": "array",
                      "got": type(handles).__name__,
                      "fix": '{"handle": [12]}；空数组 [] 表示清空选中'})
        for idx, h in enumerate(handles):
            self._resolve(state, h, f"handle[{idx}]")
        before_paths = list(ui["selection_paths"])
        after_paths = [self._logical(state, h) for h in handles]
        changed = before_paths != after_paths
        if not handles and "selection_clear_ignored" in self.defects:
            after_paths = before_paths
            changed = False
        else:
            ui["selection"] = list(handles)
            ui["selection_paths"] = after_paths
        return self._ok(rid, {"selected": after_paths, "previous": before_paths,
                              "changed": changed})

    def _tool_editor_ui_selection_add(self, rid, args, state, dry_run):
        ui = ui_state(state)
        handles = args.get("handle")
        if not isinstance(handles, list):
            raise FakeToolError(E_INVALID_PARAMS, "handle 必须是数组",
                                data={"param": "handle", "expected": "array",
                                      "fix": '{"handle": [12, 15]}'})
        for idx, h in enumerate(handles):
            self._resolve(state, h, f"handle[{idx}]")
        added = 0
        for h in handles:
            if h not in ui["selection"]:
                ui["selection"].append(h)
                added += 1
        ui["selection_paths"] = [self._logical(state, h) for h in ui["selection"]]
        return self._ok(rid, {"selected": list(ui["selection_paths"]),
                              "added": added, "count": len(ui["selection"])})

    # -- 工具：主屏幕 ------------------------------------------------------

    def _tool_editor_ui_main_screen_switch(self, rid, args, state, dry_run):
        ui = ui_state(state)
        name = args.get("name")
        if not isinstance(name, str) or not name.strip():
            raise FakeToolError(E_INVALID_PARAMS, "缺少 name（主屏幕名）",
                                data={"param": "name",
                                      "available": list(SCREEN_TITLES),
                                      "fix": '{"name": "3D"}'})
        title = _screen_title(name)
        if title is None:
            raise FakeToolError(
                E_NOT_FOUND, f"没有名为 {name!r} 的主屏幕",
                data={"name": name, "available": list(SCREEN_TITLES),
                      "fix": "available 里选一个：" + " / ".join(SCREEN_TITLES)})
        previous = ui["screen"]
        changed = previous != title
        if not dry_run and "screen_switch_noop" not in self.defects:
            ui["screen"] = title
        return self._ok(rid, {"previous": previous, "current": title,
                              "changed": changed,
                              "visible_docks": [d["name"] for d in ui["docks"]
                                                if d["visible"]]})

    def _tool_editor_ui_dock_toggle(self, rid, args, state, dry_run):
        ui = ui_state(state)
        name = args.get("name")
        if not isinstance(name, str) or not name.strip():
            raise FakeToolError(E_INVALID_PARAMS, "缺少 name（停靠面板名）",
                                data={"param": "name",
                                      "available": [d["name"] for d in ui["docks"]],
                                      "fix": '{"name": "Scene"}'})
        low = name.strip().lower()
        for dock in ui["docks"]:
            if dock["name"].lower() == low:
                before = dock["visible"]
                if not dry_run:
                    dock["visible"] = not before
                return self._ok(rid, {"name": dock["name"],
                                      "visible": dock["visible"],
                                      "changed": dock["visible"] != before,
                                      "previous": before}, dry_run=dry_run)
        raise FakeToolError(E_NOT_FOUND, f"没有名为 {name!r} 的停靠面板",
                            data={"name": name,
                                  "available": [d["name"] for d in ui["docks"]],
                                  "fix": "available 里选一个"})

    def _tool_editor_ui_dialog_cancel(self, rid, args, state, dry_run):
        # headless 下不会有打开的对话框；这里诚实回 precondition_failed 而不是假成功。
        raise FakeToolError(
            E_PRECONDITION, "当前没有打开的对话框，没有可取消的目标",
            data={"need": "open_dialog", "fix": "先让某个工具触发对话框，再调用 dialog.cancel"})

    # -- 工具：命令 --------------------------------------------------------

    def _tool_editor_ui_command_run(self, rid, args, state, dry_run):
        ui = ui_state(state)
        name = args.get("name")
        confirm = bool(args.get("confirm", False))
        if not isinstance(name, str) or not name.strip():
            raise FakeToolError(E_INVALID_PARAMS, "缺少 name（命令键）",
                                data={"param": "name",
                                      "fix": '{"name": "spatial_editor/tool_move"}'})
        keys = [c["key"] for c in ui["commands"]]
        if name not in keys:
            if "command_run_internal" in self.defects:
                raise FakeToolError(E_INTERNAL, "内部错误")
            # 与真引擎 editor_ui_internal.h 的 _similar_commands 保持同一语义：
            # 先比"末段完全相同"（记错前缀是最常见的误用：tool_move 少了 spatial_editor/），
            # 再比"整键包含"。**不**给"随便凑几条"的兜底 —— 假服务端比引擎宽松，
            # 断言就会在真机上红（这条正是这么发现的）。
            similar = _similar_command_keys(name, keys, 8)
            if "command_similar_empty" in self.defects:
                # 负向对照：similar 永远是空数组（H5b 必须变红）。
                similar = []
            raise FakeToolError(
                E_NOT_FOUND, f"命令面板里没有这个命令键：{name}",
                data={"name": name, "similar": similar,
                      "fix": "用 similar 里的 key 重试，或先调 editor_ui.command.list"})
        destructive = any(tok in name.lower() for tok in
                          ("save", "export", "quit", "reload", "delete", "remove", "clear"))
        if destructive and not confirm:
            raise FakeToolError(
                E_CONFIRM, f"{name} 会改动磁盘上的资源，需要二次确认",
                data={"command": name, "destructive": True,
                      "fix": '带 {"confirm": true} 重发同一请求'})
        return self._ok(rid, {"command": name, "executed": True,
                              "dialog_opened": False,
                              "snapshot_after": self.ui_snapshot(state)})


# ---------------------------------------------------------------------------
# 客户端侧助手
# ---------------------------------------------------------------------------

class UiResult:
    """一次 tools.call 的结果（成功或失败都装得下）。"""

    def __init__(self, ok, envelope=None, error=None):
        self.ok = ok
        self.envelope = envelope or {}
        self.error = error

    @property
    def result(self):
        body = self.envelope.get("result")
        return body if isinstance(body, dict) else {}

    @property
    def dry_run(self):
        return bool(self.envelope.get("dry_run"))

    @property
    def undo_seq(self):
        return self.envelope.get("undo_seq")

    @property
    def code(self):
        return getattr(self.error, "code", None)

    @property
    def message(self):
        return getattr(self.error, "message", "") or ""

    @property
    def data(self):
        data = getattr(self.error, "data", None)
        return data if isinstance(data, dict) else {}

    def get(self, key, default=None):
        return self.result.get(key, default)

    def __repr__(self):
        if self.ok:
            return f"UiResult(ok=True, result={sorted(self.result)})"
        return f"UiResult(ok=False, code={self.code}, message={self.message!r})"


def ui_call(rpc, name, args=None, dry_run=None, timeout_ms=None, confirm=None):
    """tools.call 的包装：一律走 tools.call（直接调点分名会走 RPC 兜底回 -32601）。"""
    ok, payload = call_tool(rpc, name, args, dry_run, timeout_ms, confirm)
    if ok:
        envelope = payload if isinstance(payload, dict) else {"result": payload}
        return UiResult(True, envelope=envelope)
    return UiResult(False, error=payload)


# 错误回包里"能照抄的东西"的键名。任务书要求 available/fix/similar/hint 四选一；
# 实现里还有 allowed/supported/expected 这类等价物，一并认，但会在报告里说清楚。
SELF_HEAL_KEYS = ("available", "fix", "similar", "hint",
                  "allowed", "supported", "expected", "example")

# 明显的空泛文案：命中任何一个就不算"能自纠"。
GENERIC_MESSAGES = {"参数非法", "参数错误", "invalid params", "invalid_params",
                    "bad request", "错误", "failed"}


def self_heal_evidence(result):
    """从错误回包里收集"能照抄的东西"，返回 (命中的键列表, 证据字典)。

    键列表里 data 里的键用原名（available/fix/similar/hint/allowed/...），
    只有 HTTP 层之外的顶层 ``hint`` 会被标成 "hint(顶层)" 以便区分。
    """
    if result is None or result.ok:
        return [], {}
    found = []
    evidence = {}
    hint = getattr(result.error, "hint", None)
    if hint:
        found.append("hint(顶层)")
        evidence["hint(顶层)"] = hint
    for key in SELF_HEAL_KEYS:
        if key in result.data:
            if key not in found:
                found.append(key)
            evidence[key] = result.data[key]
    return found, evidence


def data_has_self_heal(result):
    """严格版：data 里必须真的带 available/fix/similar/hint（或等价物）。

    顶层 hint 不算——任务是"错误回包里 data 里有能照抄的东西"。
    """
    if result is None or result.ok:
        return False
    return any(key in result.data for key in SELF_HEAL_KEYS)


def message_is_specific(result):
    """错误 message 是否"说了人事"：不是空泛文案，且至少有 8 个字符。"""
    text = (result.message or "").strip()
    if len(text) < 8:
        return False
    return text.lower() not in GENERIC_MESSAGES


class UiSession:
    """界面相关的高层读写助手。断言里只出现语义方法，不出现裸 dict 取值。"""

    def __init__(self, rpc):
        self.rpc = rpc

    # -- 工具调用 ----------------------------------------------------------

    def call(self, name, args=None, dry_run=None, confirm=None):
        return ui_call(self.rpc, name, args, dry_run, confirm=confirm)

    # -- 独立读路径 --------------------------------------------------------

    def snapshot(self, sections=None):
        """读界面状态；sections 给定时只取那几段。返回 (UiResult, 段字典)。"""
        args = {}
        if sections:
            args["filter"] = {"sections": list(sections)}
        res = self.call("editor_ui.state.snapshot", args)
        return res, res.result

    def snap(self):
        res, body = self.snapshot(["snap"])
        return res, (body.get("snap") or {})

    def tool_mode(self):
        res, body = self.snapshot(["tool_mode"])
        return res, ((body.get("tool_mode") or {}).get("current"))

    def screen_title(self):
        res, body = self.snapshot(["main_screen"])
        return res, ((body.get("main_screen") or {}).get("title"))

    # -- 相机 --------------------------------------------------------------

    def camera(self):
        res = self.call("editor_ui.viewport.camera.get", {})
        return res, res.result

    def distance(self):
        """相机 distance 在 viewports[i] 里，不在顶层（真机实测形状）。"""
        res, body = self.camera()
        if not res.ok:
            return res, None
        index = body.get("active_index") or 0
        viewports = body.get("viewports") or []
        if not isinstance(viewports, list) or index >= len(viewports):
            return res, None
        return res, viewports[index].get("distance")

    # -- 选中 --------------------------------------------------------------

    def selection(self):
        res = self.call("editor_ui.selection.get", {})
        return res, res.result

    def selection_paths(self):
        res, body = self.selection()
        paths = body.get("paths")
        if isinstance(paths, list):
            return res, paths
        # 兼容 {nodes:[...]} 形状（任务书第 11 条这么写的；实现是 paths）
        nodes = body.get("nodes")
        if isinstance(nodes, list):
            return res, [n.get("path") for n in nodes if isinstance(n, dict)]
        return res, []

    # -- 场景 --------------------------------------------------------------

    def tree(self, depth=8):
        res = self.call("scene.tree.get", {"depth": depth})
        return res, res.result

    def root_handle(self):
        res, body = self.tree()
        if not res.ok:
            return res, None
        cand = body.get("root_handle")
        if isinstance(cand, int) and not isinstance(cand, bool):
            return res, cand
        nodes = body.get("nodes") or []
        if nodes and isinstance(nodes[0], dict):
            handle = nodes[0].get("handle")
            if isinstance(handle, int) and not isinstance(handle, bool):
                return res, handle
        return res, None

    def node_count(self):
        res, body = self.tree()
        if not res.ok:
            return res, None
        nodes = body.get("nodes")
        return res, len(nodes) if isinstance(nodes, list) else None

    def close(self):
        try:
            self.rpc.ws.close()
        except Exception:  # noqa: BLE001 —— 收尾失败不该盖住断言结果
            pass
