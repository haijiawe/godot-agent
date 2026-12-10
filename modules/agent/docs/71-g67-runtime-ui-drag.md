# 71. G67：游戏内 Control/UI 路径化点击与原子拖拽

> 状态：已实现并真机验收。G67 时工具面 64 个 / 12 个能力位（G68 后为 67 个）。
> 目标：让 agent 在运行中的游戏里不只知道“有哪些节点”，还能像人一样找到界面控件、点它，并完成一次按下—移动—抬起的拖拽。

## 1. 新增能力

| 能力 | 工具 | 契约 |
|---|---|---|
| 实时 Control 查询 | `runtime.ui` `action=query` | 从 `/root` 或指定路径 BFS，按 `name/text/type/visible_only/depth/limit` 过滤，返回 `path/name/class/text/visible/visible_in_tree/disabled/mouse_filter/focus_mode/rect/center` |
| 路径化点击 | `runtime.ui` `action=click` | 按精确 `path` 找 Control，校验可见、可用、非 `MOUSE_FILTER_IGNORE`、非空矩形、位于根视口；向控件中心注入 motion→press→release；`dry_run=true` 只回 `would_click` 与坐标 |
| 原子拖拽 | `runtime.input` `kind=drag` | 一次调用完成 `from` 定位 motion→press→`steps` 次线性 motion→release；`from/to` 为根视口归一化坐标，`button` 支持 left/right/middle，`steps` 1..64 |

`runtime.ui` 是 T3、`editor_only=true`、`runtime.control`、requires `runtime.read`、`dry_run=true`。`runtime.input kind=drag` 沿用 `runtime.input` 的 T3 / `runtime.control` 分级。G255 在同一工具上补了 `focus/type/scroll`，见 `docs/255`。

## 2. 查询语义

- `path` 在 `action=query` 时表示子树根，默认 `/root`；在 `action=click` 时表示精确目标路径。
- `depth` 0..16，相对查询根；`limit` 1..500。达到上限后 `truncated=true`，不会静默截断。
- `name` 与 `text` 是大小写不敏感的子串匹配；`type` 走 `Object::is_class`，因此 `Button` 能匹配子类，`Control` 能匹配所有控件。
- `visible_only` 默认 true，按 `is_visible_in_tree()` 过滤；查隐藏控件要显式传 false。
- `rect` 是 `Control::get_global_transform_with_canvas()` 变换后的画布矩形，`center` 是它的中心；对普通 CanvasLayer UI 就是点击坐标。
- 查询结果同时回 `viewport_width/height` 与 `window_width/height`，便于调用方判断坐标空间。

## 3. 点击语义

点击不是“直接发 pressed 信号”，而是走 Godot 的真实输入链：

1. 校验目标：存在、是 `Control`、`is_visible_in_tree()`、不是 `MOUSE_FILTER_IGNORE`、不是 disabled 的 `BaseButton`、尺寸非零。
2. G67 时只接受根视口内的 Control，SubViewport 里的 Control 回 `unsupported` / `reason=subviewport`；G70 起改为直接 `Viewport::push_input(event, true)`，按 Control 所属视口注入本地坐标，SubViewport 也可点击。
3. 计算中心点；桌面窗口下中心必须在根视口内，否则 `not_clickable` / `reason=outside_viewport`。
4. 发一条移动到中心的 `InputEventMouseMotion`，再发 `InputEventMouseButton` press/release；press 的 `button_mask` 加对应位，release 前清掉。
5. `dry_run=true` 只做 1–4 的校验并回 `would_click=true`、`position`、`rect`，不发任何事件。

返回 `clicked=true` 只表示事件已注入，不保证控件业务逻辑一定执行；验收要回读游戏状态（例如 `runtime.command get_state`）。

## 4. 拖拽语义

- `from`/`to` 默认按根视口归一化；G70 起可带 `viewport` 按目标视口归一化，并通过该视口的 `push_input` 注入；G71 起 `viewport` 也可传 `SubViewportContainer`，按容器尺寸归一化后映射到唯一子视口（见 `docs/75`）。
- 先发一条到 `from` 的 approach motion，再 press；之后按 `i/steps` 从 `from` 线性插值到 `to`，每条 motion 都带当前 `button_mask`；最后在 `to` release。
- 拖拽期间临时关闭 `Input::use_accumulated_input`，让每个 motion 都独立送达；结束后恢复原值。否则 Godot 会把同一帧的多条 motion 合并成一条，拖拽步数失真。
- 如果目标鼠标键已经按下，回 `precondition_failed`，要求先 `runtime.release_all`，避免隐式的“第二次按下”。
- 滚轮键不允许用于拖拽；`steps` 超出范围会被规格层拒绝。

## 5. 边界

- 只处理 `Control`；3D 物理拾取、`Node2D` 自绘命中不在本工具范围。G70 起 `SubViewport` 内的 Control 也支持。
- 不做遮挡检测：如果另一个控件盖住目标中心，事件会按 Godot 的 GUI 顺序落到上层控件。路径化点击是“把指针放到这个控件中心”，不是“强制这个控件收到事件”。
- 不发送 OS 级鼠标事件，不保证窗口外点击、真实鼠标位置或系统焦点变化。
- 不直接改 `LineEdit.text`、`Button.disabled` 等属性；这些仍走 `runtime.object set/call` 或游戏命令。
- 点击/拖拽都只发 Godot `InputEvent`，是否被游戏消费必须回读状态，不能把 `ok=true` 当成业务成功。
- `runtime.ui` 仍 editor-only；游戏进程里没有这个工具。

## 6. 真机踩坑

- **headless 根视口只有 2×2**：`get_visible_rect().size` 在 headless 下远小于 Control 的实际布局，不能用它做“控件是否在视口内”的唯一判据；headless 下跳过 `outside_viewport` 拒绝，否则所有 UI 点击都会被挡。
- **Button 需要 hovering 才按下**：`BaseButton::on_action_event()` 在 press 时要求 `status.hovering`。只发 motion + press 在 headless 下不会自动产生 hover，必须在点击前给目标控件发 `NOTIFICATION_MOUSE_ENTER`；headless 还要 `Viewport::notify_mouse_entered()` 一次，让 GUI 认为指针在视口内。
- **motion 会被合并**：`Input::parse_input_event` 默认累积输入，同一帧的 press→多步 motion→release 会被合并，`_input` 只看到 1–2 条 motion。拖拽必须临时关闭 accumulated input，否则“steps”只是回包里的数字，不是实际事件数。
- **事件注入成功 ≠ 业务成功**：G67 直接测试用游戏脚本的 `ui_clicks/last_ui_action` 回读 Button.pressed，用 `mouse_motion_count/last_mouse_position` 回读拖拽；不看工具自述。
- **headless 与真窗口要分开跑**：headless 视口只有 2×2，必须跳过 `outside_viewport` 并补 hover 通知；`--headful` 用真实窗口重跑同一组 43 项，验证真实视口尺寸下点击/拖拽与 `outside_viewport` 分支都成立。
- **拒绝分支也要有夹具**：除 hidden/disabled 外，夹具里放了 `IgnorePanel`（`mouse_filter=IGNORE`）、`ZeroControl`（0×0）和 `SubViewport/SubRoot`；G67 时断言 `mouse_filter_ignore`、`zero_size`、`unsupported/reason=subviewport`，G70 起把最后一条改为“点击成功且回 `viewport`”（SubViewport 支持）；`outside_viewport` 只在桌面窗口分支生效，由 `--headful` 覆盖。

## 7. 验收

| 测试 | 结果 |
|---|---|
| `tests/g67_runtime_ui_drag.py`（headless 直接游戏端点） | 43/0（G255 扩展 focus/type/scroll 后 63/0） |
| `tests/g67_runtime_ui_drag.py --headful`（真窗口直接游戏端点） | 43/0（真实视口、真实 GUI hover，含 outside-viewport 校验分支） |
| `tests/g67_tool_layer.py`（真编辑器外部桥 → runtime.run → runtime.ui/input） | 17/0（G255 扩展后 21/0） |
| G1 L2 / L3 | 32/0、83/0 |
| G2 | 103/0 |
| G3 | 187/0 |
| G4 | PASS |
| G23 | 57/0 |
| G65 | 69/0 |
| G66 直接 / 工具层 | 60/0、19/0 |
| C6 游戏三档 | 3/3（read 13 / write 19 / danger 28） |

构建：`%TEMP%\g67-build-7.log` EXIT=0；同构建 G1 L2/L3、G2、G3、G4、G23、G65、G66、C6 回归全绿。

## 8. 代码位置

- 端点与 UI 查询/点击：`engine/modules/agent/runtime/runtime_server.cpp` 的 `_handle_ui`、`_control_info`、`_collect_controls`。
- 拖拽：同文件 `runtime.input` 的 `kind=drag` 分支。
- 工具层：`engine/modules/agent/runtime/runtime_manager.cpp` 的 `RuntimeManager::ui`、`runtime_tool.cpp` 的 `tool_runtime_ui`。
- 契约：`specs/tools/runtime.toml`；生成物 `engine/modules/agent/register_tools.cpp`。
- 夹具：`tests/fixtures/g4-project/g4_game.gd` / `.tscn`（StartButton、DisabledButton、HiddenButton、NameEdit、ScoreLabel；`ui_clicks/last_ui_action/mouse_motion_count`）。
