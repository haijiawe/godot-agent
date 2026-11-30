<!--
dir
purpose: T1 工具实现，一个命名空间一个文件（scene_node/resource/fs/…）
owner: engine
layer: 3
depends: [protocol, handle, undo, event, metrics, dispatch]
forbidden: [io]
-->
# engine/modules/agenthost/tools/builtin/ — 内建工具

一个文件一个命名空间。改 `scene.*` 的代码不会碰到 `engine.*` 的行号，
review 时也不需要在一万行的"工具总表"里找。

## 文件

| 文件/目录 | 工具 |
|---|---|
| `register_builtin_tools.h/.cpp` | 注册入口：`register_builtin_tools(ToolRegistry&)` |
| `scene/` | `scene.*`、`animation.*`、`tilemap.*`、`gridmap.*`（场景节点读写与运行状态，见该目录 README） |
| `resource/` | `resource.*`（含 `resource.material.*`）、`fs.*`、`engine.info/stats`、`render.screenshot` |
| `runtime/` | `runtime.*`、`audio.bus.*`（游戏进程运行时状态与音频总线，见该目录 README） |
| `editor_tools.cpp` | `editor.undo`、`editor.selection.get`、`editor.scene.open` |
| `editor_ui_tools.cpp` | `editor_ui.*` 的工具表与注册（25 个） |
| `editor_ui_internal.h` | `editor_ui.*` 共用的 helper（快照、面板/窗口遍历、截图、命令层） |
| `editor_ui_risk_internal.h` | 对话框 helper 与风险分级表（`UiRisk`、`_command_risk_table`、`_dialog_is_destructive`） |
| `editor_ui_read_tools.cpp` | `editor_ui.*` 的 T1 只读实现（8 个） |
| `editor_ui_write_tools.cpp` | `editor_ui.*` 的非视口写实现（5 个） |
| `editor_ui_view_tools.cpp` | `editor_ui.*` 的视口/命令写实现（6 个） |
| `input/` | `editor_ui.viewport.{click_at,drag,gizmo_drag,box_select}`（T3 输入注入，4 个，见该目录 README） |
| `logs/`、`script/` | `logs.*`、`script.*`（见各自 README） |

`scene.node.find`（M2 补）是 agent 拿句柄的标准入口：`scene.tree.get` 只给结构，
想按名字/类型定位具体节点、又不想逐层展开时用它。`resource.*`、`fs.*` 仍按
`specs/tools/*.toml` 逐个补。

## `scene.node.find` 的遍历上限

三道上限同时生效，任何一道触发都置 `truncated = true`（见硬规则 3）：

| 上限 | 值 | 为什么 |
|---|---|---|
| 访问节点数 | `kMaxVisitedNodes = 5000` | 与 `scene.tree.get` 共用；20 万节点的场景不能一次走穿 |
| 递归深度 | `kMaxFindDepth = 64` | 一万层的父子链在 5000 次访问内就能打穿主线程栈 |
| 返回条数 | 参数 `limit`，默认 20，上限 1000 | 超出按 specs/protocol.toml 的例外**夹取**而非报错 |

`count` 恒等于 `matches.size()`（spec 没有 `total_matched` 字段），"还有更多"
只由 `truncated` 表达——所以不要在结果里另造一个总数。

## 写一个工具的四步

```cpp
// 1. 参数表：与 specs/tools/scene.toml 的 [[tool.params]] 逐字段一致
const ParamSpec kMyParams[] = {
    { "handle", "handle", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr, "说明" },
    //                                    ↑min      ↑max      ↑clamp_high
};

// 2. 实现：只读 ctx.args（校验过的、默认值已填好的副本），不重复校验
ToolOutcome _tool_my_thing(ToolContext &ctx) {
    const int handle = (*ctx.args)["handle"];
    // ... 干活 ...
    return ToolOutcome::success(result);   // 或 ToolOutcome::failure(rpc::ErrorCode::NotFound, "人话", data)
}

// 3. 声明：name/namespace/capability/tier 必须与 spec 一致
//    第 5 个字段 tier 是 specs/tools/*.toml 的 tier，漏了 tools.list 就报空字符串。
const ToolDef kMyTools[] = {
    { "scene.my.thing", "scene", "scene.read", "一句话说明", "T1", false, false, false, kMyParams, 1, &_tool_my_thing },
};

// 4. 注册
void register_scene_tools(ToolRegistry &r) { for (const ToolDef &d : kMyTools) { r.add(d); } }
```

## 三条硬规则

1. **错误码只从 `rpc::ErrorCode` 拿**，不许写 `-32007` 这样的字面量
   （`tools/check-layout.py` 会拒绝）。错误码的数值只许存在于
   `protocol/errors.gen.h`。
2. **必须给句柄而不是返回裸指针/ObjectID**。返回给 agent 的节点一律走
   `ctx.handles->acquire(node, ctx.peer_id)`，拿到的整数才是跨帧可用的引用。
   `acquire` 返回 0 表示租约满 → 回 `quota_exceeded`，不要硬塞。
3. **截断必须说出来**。结果被 `limit` 截断、被遍历上限截断、或
   `ctx.args_clamped` 为真，都要让 `truncated = true`。agent 判断"场景里到底有什么"
   完全依赖这个标志；少置一次，它就会拿不完整的数据做完整判断。

## 只读工具的"默认值"陷阱

`scene.node.get` 默认只返回**非默认值**（Node3D 有 100+ 属性，全给会烧掉几千 token）。
判断方式是 `ClassDB::class_get_default_property_value`，它查询的是**类**的默认值，
不是实例的。对挂了脚本的节点，这会把"脚本把值改成和类默认值一样"误判成默认值——
这是可接受的近似：代价是一次多余的属性（如果值不同）或漏报（如果值相同且确实改了）。

`include_defaults = true` 时不做过滤，直接全给。

## 写工具的准入条件

写工具（`undo = true`）的前置条件是 `undo/` 落地：`EditorUndoRedoManager` 包装 +
逆操作表。已经满足，所以 `scene_write.cpp` 里的写工具是注册的。

但**注册**不等于**可见**：`dispatch/dispatcher.cpp` 的 `_is_visible()` 有两段门槛，
能力位满足之后还要看 `undo_available_`——撤销栈不可用（模板构建、无打开的编辑场景）
时，写工具会从 `tools.list` 里消失，而不是"看得见但一调就失败"。理由：`tools.list`
是 agent 推断自己能力边界的唯一来源，一条永远失败的条目会被它当成网络抖动或参数
错误反复重试。

## editor_ui（UX 操作，25 个工具）

契约 `specs/tools/editor_ui.toml`（25 个），机制与取舍 `docs/14-ux-operations.md`。
本目录实现 **T1 全部 8 个 + T2 全部 11 个 + T3 全部 6 个**。T3 只在危险启动档
（`--agent-allow-danger`）可见，见下面「T3（危险档）」。

| tier | 工具 | 走哪一层 |
|---|---|---|
| T1 | `state.snapshot`、`dock.list`、`viewport.camera.get`、`selection.get`、`menu.list`、`command.list`、`dialog.list`、`screenshot` | 只读：直接读状态对象（L2） |
| T2 | `main_screen.switch`、`dock.toggle`、`tool_mode.set`、`snap.set`、`viewport.camera.set`、`viewport.focus_selection`、`viewport.zoom`、`selection.set`、`selection.add`、`command.run`、`dialog.cancel` | 优先 L1 命令层，其次 L2 状态层 |
| T3 | `viewport.click_at`、`viewport.drag`、`viewport.gizmo_drag`、`viewport.box_select`、`dialog.accept`、`control.press` | 输入注入（`Viewport::push_input`）+ 按钮 `emit_signal`，只在危险档注册 |

### 每一处为什么选 L1 还是 L2

| 动作 | 用什么 | 为什么不是另一条 |
|---|---|---|
| 切主屏幕 | `EditorMainScreen::set_current_tab()`（L2） | 命令层没有稳定的"切到指定屏幕"命令键，只有 next/prev，无法指定目标 |
| 切 3D 工具模式 | 命令层 `spatial_editor/tool_select` 等 | 3D 侧 `Node3DEditor::get_tool_mode()` 只有 getter，写入在 private 的 `_menu_item_pressed` |
| 切 2D 工具模式 | `CanvasItemEditor::set_current_tool()`（L2） | 2D 侧有公开 setter，状态层比注入快捷键更直接 |
| 吸附开关与步长 | `Node3DEditor::get_state()/set_state()`（L2） | 点 Configure Snap 对话框要处理模态窗口与数值输入，副作用面更大；字典写入是同一个后端的公开入口 |
| 网格显示 | 命令层 `spatial_editor/view_grid` | `set_state()` 不处理 `show_grid`（只读得到、写不回去） |
| 相机位置/朝向 | `Node3DEditorViewport::set_state()`（L2） | 命令层只能做"聚焦/对齐"这类相对动作，没有"放到这个坐标" |
| 聚焦选中 | 命令层 `spatial_editor/focus_selection` | 命令层与菜单项走同一条路径，行为与用户按键一致；失败再退化到 `viewport->focus_selection()` |
| 缩放视口 | 改相机 `distance`（L2） | 3D 没有"zoom"这个量的公开 setter，缩放就是距离；2D 侧无公开 setter → `unsupported` |
| 选中集 | `EditorSelection::add_node/remove_node/update`（L2） | 点场景树要算坐标，且要处理折叠/滚动状态 |
| 执行命令 | `EditorCommandPalette::execute_command()`（L1） | 这就是命令面板本身，最稳的一层 |
| 关对话框 | 对取消按钮 `emit_signal(pressed)` | 等价于用户点取消，走引擎自己的 `_cancel_pressed()`；伪造 Esc 按键会依赖焦点 |

### T3（危险档）

六个 T3（`viewport.click_at`、`viewport.drag`、`viewport.gizmo_drag`、
`viewport.box_select`、`dialog.accept`、`control.press`）都**只在 `--agent-allow-danger` 启动档下注册**
（24 个能力位 / 108 个工具；只读档 7/33、写档 16/96）。理由不是安全剧场，而是这些
动作的共同点到今天仍然成立：

1. **会碰到用户正在进行的输入状态。** `push_input` 注入的按下事件必须配对着抬起，
   否则真实鼠标的左键状态会一直按着。因此每个工具都用 RAII 成对收尾
   （`_InpPairGuard`：`hold()` 配 `disarm()`），异常路径也不留半个按下的键。
   唯一的例外是 `pressed_only=true`，它在回包里带 warning 明说"还需要再调一次补释放"。
2. **语义依赖当前视口状态。** 点 (x,y) 命中什么取决于相机、缩放、gizmo 状态与遮挡，
   所以这些工具**一律默认 `dry_run = true`**：先回"会产生哪几条事件、会命中什么"，
   由调用方确认之后再显式关掉预演。
3. **`dialog.accept` 可能丢用户数据。** 确定按钮后面可能是"覆盖文件""丢弃未保存的
   修改"。判据见 `editor_ui_risk_internal.h` 的 `_dialog_is_destructive()`（四条：
   取消按钮是"丢弃"类文字、正文提到未保存且有未保存场景、FileDialog 的路径已存在、
   按钮文字是"覆盖/替换"类），**四条都不中时兜底返回 true**——宁多问一次，也不要
   替用户丢工作。

两条拦截必须分清（`docs/07` §6）：

| 情况 | 回什么 | 怎么继续 |
|---|---|---|
| `destructive`（命令或对话框） | `-32012 ConfirmationRequired` + `data.confirm_token` | 带 `confirm=<token>` 重试；`allow_risk` **不能**绕过 |
| `opens_dialog`（命令会弹窗） | `-32011 PreconditionFailed` + `data.fix` | 传顶层 `allow_risk = true` 再来；这类不发 token（缺的是参数不是签字） |

坐标约定（踩过的坑，见 `docs/16` §7.30）：`coordinate_space` 默认 `"screen"`
（主窗口坐标），headless 下 3D 视口只有 **279×73**，控件还有偏移，所以测试与脚本
**必须显式传 `coordinate_space = "viewport"`**。越界回 `-32602` + `data.viewport_rect`
+ `data.got`，不做静默夹取。位移小于 2 px 的 drag 直接拒（`data.min_travel`），
因为引擎会把它当成点击（`docs/16` §7.29）。

`gizmo_drag` 在 headless 下取不到 gizmo（`Node3DEditor` 没有公开的 `set_tool_mode`，
三个模式的 gizmo 都没绘制），于是稳定回 `-32011` + `"3D 视口没有显示 gizmo"`。
这是**诚实失败**，集成测试把它记为已知 WARN，不伪造句柄去"验过"。

撤销口径：`drag` / `gizmo_drag` 改的是 transform，`undo = true`；
`click_at` / `box_select` 只改选中集，`undo = false`（同 T2 的硬规则 1）。

### 能力位

`capability` 严格照 spec：`editor.ui.read` / `editor.ui.write` / `editor.ui.dialog`，
`selection.*` 复用 `editor.select`，`screenshot` 复用 `render.read`。
`editor.ui.input` 只给四个 T3 输入注入工具用（`dialog.accept` 仍走 `editor.ui.dialog`）。

### 三条一起看的硬规则

1. **`undo` 全部为 `false`。** 切面板、移相机、改选中不是"场景或资源内容"的变化，
   进撤销栈会让用户按一次 Ctrl+Z 把视野改回去（`docs/14` §5）。
2. **每个 T2 都返回 `snapshot_after`。** 没有"人能看见的变化"作为证据的写操作视为
   未完成（`docs/14` §3）。
3. **`dry_run` 只认外层。** 内层 `args.dry_run` 只是宽容接受；外层没说要预演时，
   内层写了会报 `invalid_params` 而不是"按预演执行"——否则调用方以为只是问问，
   界面其实已经改了。

### 依赖的上游 API（4.8 master 实测）

| 用途 | 入口 |
|---|---|
| 命令层 | `EditorCommandPalette::execute_command()`（`editor/settings/editor_command_palette.cpp:253-266`，无脚本绑定） |
| 主屏幕 | `EditorMainScreen`（`editor/editor_main_screen.h:52`）；`EditorNode::get_editor_main_screen()`（`editor/editor_node.h:784`） |
| 面板 | `EditorDockManager::get_dock_container/get_dock_by_name`（`editor/docks/editor_dock_manager.h:135/136`） |
| 视口相机 | `Node3DEditor::get_editor_viewport()`（`editor/scene/3d/node_3d_editor_plugin.h:537`）、`Node3DEditorViewport::get_state/set_state`（`node_3d_editor_viewport.cpp:5329/5170`） |
| 2D 视口 | `CanvasItemEditor::get_zoom/get_view_offset`（`editor/scene/canvas_item_editor_plugin.h:490/491`，**只有 getter**） |
| 选中集 | `EditorSelection`（`editor/editor_data.h:278`）；`EditorInterface::get_selection()`（`editor/editor_interface.h:109`） |
| 截图 | `Viewport::get_texture()->get_image()`（`scene/main/viewport.h:575`）；HDR2D 需 `linear_to_srgb()` |
| 对话框 | `AcceptDialog::get_cancel_button()`（`scene/gui/dialogs.h:140`）；取消 = 对按钮 `emit_signal(pressed)` |

### 已知道的上游限制（都在返回值里说清楚，不静默降级）

| 限制 | 表现 |
|---|---|
| 3D `list_select/lock/unlock/group/ungroup` 无命令键、无 setter | `tool_mode.set` 回 `unsupported` |
| `Node3DEditor::set_state()` 不处理 `show_grid` | `snap.set` 的 `grid` 走命令层；`vertex` 回 `unsupported` |
| 2D 的 `zoom`/`view_offset` 无公开 setter | `viewport.zoom` / `viewport.camera.set` 的 2D 分支回 `unsupported` |
| `Node3DEditor::set_state()` 不处理 `fov` | `viewport.camera.set` 改 fov 时返回 `warnings`，不静默忽略 |
| 引擎没有给外部的文字栅格化入口 | `screenshot` 的 `annotate.label` 画不出来，标记框照画并置 `warnings` |
| `Node::is_read_only()` 在 4.8 已移除 | `selection.get` 的 metadata 用 `owned`（有无 owner）代替 |
| `tools.list detail="schema"` 不输出 `tier` | 与本目录无关，记录在 `docs/` 的已知缺口里 |

### 模板构建（`godot_template`）

整个 editor_ui 只在 `#ifdef TOOLS_ENABLED` 内编译；不带编辑器时 9 个源文件全部退化为
空 TU，`register_editor_ui_tools()` 一个工具都不注册。理由同写工具：`tools.list`
里看得见却永远不可能成功的条目比不存在更糟（导出后的游戏里没有编辑器界面）。
