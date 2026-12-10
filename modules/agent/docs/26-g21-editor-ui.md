# G21 编辑器 UI 高层工具

> 状态：**已完成并真机验收**。新增 `editor.ui_query`、`editor.ui_edit`、`editor.ui_act` 三个产品工具；产品工具从 44 增至 **47 个 / 12 个能力位**。真机 `tests/g21_editor_ui.py` **56 项 0 失败**；同构建 G1/G2/G3/C6/G11/G15/G16/G17/G18/G19/G20 回归全绿。本文记录契约、实现取舍、验收证据与明确边界。

## 1. 范围与取舍

v1 的 `editor_ui` 有 28 个低层工具（T1 9 / T2 13 / T3 6），覆盖主屏幕、Dock、工具模式、吸附、视口相机、输入注入、菜单、命令面板、控件、对话框、截图。v2 不 1:1 搬这套工具面，只保留三个高层入口：

| 工具 | 能力位 / 档 | 用途 | 不做 |
|---|---|---|---|
| `editor.ui_query` | `editor.read` / T1 / editor-only | 在编辑器 UI 树中按文本/名称/类型/路径查控件、菜单、对话框；读可见性、文本、矩形、选项、菜单项、对话框内容 | 不改状态；不截图；不注入输入 |
| `editor.ui_edit` | `editor.control` / T2 / editor-only / `dry_run=true` | 给 `LineEdit`/`TextEdit` 设文本，给 `OptionButton`/`ItemList`/`TabBar` 选项，或聚焦控件 | 不按按钮；不点菜单；不应答对话框 |
| `editor.ui_act` | `editor.control` / T3 / editor-only / `dry_run=true` | 按 `BaseButton`、激活 `PopupMenu` 条目、accept/cancel `AcceptDialog` | 不伪造鼠标/键盘事件；不点 `FileDialog` 的 accept；不遍历视口坐标 |

三个工具复用已有能力位，不新增第 13 个能力位。T1/T2/T3 的切分按“读 → 改控件状态 → 触发任意界面动作”分，而不是按 v1 的 28 个对象分。

**为什么不恢复 28 个工具**：v2 的调用方是模型，不是脚本 API。`main_screen.switch`、`dock.toggle`、`tool_mode.set`、`snap.set`、`viewport.camera.*` 这些能力都可以由 `editor.ui_query` 找到对应按钮/菜单后用 `editor.ui_act` 触发；`click_at/drag/gizmo_drag/box_select` 依赖视口坐标和输入事件，属于另一类“画布输入”，不放进 G21。G21 先把“控件级 UI 操作”做成可查询、可定位、可回读的闭环。

## 2. 契约

### 2.1 `editor.ui_query`

| 参数 | 类型 | 必填 | 默认 | 约束 |
|---|---|---|---|---|
| `action` | string | 否 | `"query"` | `query` / `dialogs` |
| `query` | string | 否 | `""` | 大小写不敏感，匹配 `path/name/type/kind/text/title` |
| `kind` | string | 否 | `""` | 类别（`button`、`line_edit`、`option_button`、`item_list`、`tab_bar`、`popup_menu`、`dialog`、`control`…）或类名 |
| `visible_only` | bool | 否 | `true` | `true` 只返回 `is_visible_in_tree()` / `Window::is_visible()` 为真的节点 |
| `include_menu_items` | bool | 否 | `false` | 给 `PopupMenu` / `MenuButton` 附带 `items` |
| `limit` | int | 否 | 200 | 1..1000 |

返回 `action`、`nodes[]`、`returned`、`matched`、`truncated`、`scanned`。节点字段：

| 字段 | 说明 |
|---|---|
| `path` | `Node::get_path()` 绝对路径，可直接作为 `editor.ui_edit/act` 的 `target` |
| `name` / `type` / `kind` / `text` / `title` | 节点名、类名、高层类别、显示文本/标题 |
| `visible` / `focused` / `rect` | 可见、聚焦、全局矩形 `[x,y,w,h]` |
| `disabled` / `pressed` / `toggle_mode` | `BaseButton` 状态 |
| `editable` / `placeholder` | 文本控件状态 |
| `selected` / `items` / `item_count` | `OptionButton` / `ItemList` 的选中项与条目 |
| `tab_count` / `current_tab` / `tabs` | `TabBar` 状态 |
| `items[]` | `PopupMenu` / `MenuButton` 的菜单项：`index/id/text/disabled/separator/checked/submenu` |
| `dialog` | `AcceptDialog` 的 `title/text/ok_text/cancel_text/file/current_path/file_mode` |

`action="dialogs"` 只返回 `AcceptDialog` 节点；`visible_only=false` 可以查隐藏对话框。未知 `action`、`limit` 越界返回 `invalid_params`。

### 2.2 `editor.ui_edit`

| 参数 | 类型 | 必填 | 默认 | 约束 |
|---|---|---|---|---|
| `action` | string | 否 | `"set_text"` | `set_text` / `select` / `focus` |
| `target` | string | 是 | — | 绝对路径、控件名或唯一可见标签 |
| `value` | string | 否 | `""` | `set_text` 的文本；`select` 的条目文本或索引 |

- `set_text` 只接受 `LineEdit` / `TextEdit`；写后回读 `text`。
- `select` 只接受 `OptionButton` / `ItemList` / `TabBar`；按精确文本或索引选择，找不到返回 `not_found`。
- `focus` 调 `Control::grab_focus()`，返回 `focused` 回读。
- `dry_run=true` 只解析目标与类型，返回 `dry_run=true/applied=false`，不改状态。
- 目标不唯一返回 `conflict` + `candidates`；目标不存在返回 `not_found`；类型不支持返回 `unsupported`。

### 2.3 `editor.ui_act`

| 参数 | 类型 | 必填 | 默认 | 约束 |
|---|---|---|---|---|
| `action` | string | 否 | `"press"` | `press` / `menu` / `dialog` |
| `target` | string | 是 | — | 绝对路径、控件名、唯一标签、菜单按钮名或对话框标题 |
| `value` | string | 否 | `""` | 菜单项文本/索引；对话框 `accept`/`cancel` |

- `press`：`BaseButton` 必须存在且未 disabled；真写时 `emit_signal("pressed")`。
- `menu`：目标可以是 `MenuButton` 或 `PopupMenu`；按 `value` 找条目，`PopupMenu::activate_item(index)`；禁用项/分隔符返回 `precondition_failed`。
- `dialog`：目标必须是 `AcceptDialog`；`accept` 点 OK 按钮，`cancel` 点取消按钮；普通 `AcceptDialog` 没有取消按钮时 `hide()` 并发出 `canceled`。`FileDialog` 的 `accept` 被拒绝（可能覆盖文件），`cancel` 允许。
- `dry_run=true` 返回 `would_press` / `would_activate`，不触发。
- 所有 action 都返回目标路径与人类可读文本；对话框额外返回 `visible_after`。

## 3. 实现要点

`engine/modules/agent/editor/editor_ui_tools.cpp`：

1. UI 树从 `EditorNode::get_gui_base()` 开始收集 `Control`/`Window`；对话框窗口从 `SceneTree` 根节点的子窗口收集，按指针去重。扫描上限 20000 个节点，避免异常 UI 树拖死主线程。
2. `MenuButton` 的 `PopupMenu` 不一定挂在可见窗口树里，`editor.ui_query` 在 `include_menu_items=true` 时直接从 `MenuButton::get_popup()` 读条目；`editor.ui_act` 的 `menu` 也优先走这个 popup。
3. `target` 解析分两轮：先精确匹配绝对路径/节点名/显示文本；没有精确项才做大小写不敏感包含匹配。多个精确项直接 `conflict`，不猜。
4. `press` / 对话框按钮都发 `pressed` 信号，和真实点击走同一段处理器；`menu` 用 `PopupMenu::activate_item`，不伪造 `InputEvent`。
5. 不进 `UndoRedo`：切焦点、改输入框、点菜单不是场景/资源内容变化；场景/资源编辑仍走 `scene.mutate` / `resource.mutate` / `material.mutate`。
6. `editor.ui_query` 默认只返回可见节点。隐藏的 Dock/对话框需要显式 `visible_only=false`；这是为了让模型先看到“用户现在看得见什么”，而不是把隐藏控件当成可点目标。

## 4. 真机验收

`tests/g21_editor_ui.py` 使用夹具 `tests/fixtures/g21-project`：一个真实 `EditorPlugin` 在右上面板创建 `G21Panel`，含按钮、重复标签按钮、禁用按钮、`LineEdit`、`OptionButton`、`MenuButton`、`AcceptDialog` 和状态 `Label`。测试只通过三个产品工具操作，不直接调用插件。

| 组 | 断言 |
|---|---|
| 工具面 | 三个工具可见；47 个产品工具 |
| 查询 | 按标签找到按钮；类型/类别/可见性/路径正确；大小写不敏感；`kind=LineEdit` 过滤；`limit=1` 截断且 `matched>1` |
| 隐藏与对话框 | 默认不返回隐藏对话框；`visible_only=false` 返回；`action=dialogs` 返回；对话框 body/OK 文本可读 |
| 菜单 | `include_menu_items=true` 返回 `MenuButton` 的 `One/Two` |
| 编辑 | `set_text` 成功并触发 `text_changed`；dry-run 不改文本；`select` 选中 `Beta` 并触发 `item_selected`；未知条目 `not_found`；`focus` 后查询 `focused=true`；按钮上 `set_text` 为 `unsupported` |
| 按钮 | `press` 触发处理器；dry-run 不触发；禁用按钮 `precondition_failed`；重复标签 `conflict` + `candidates` |
| 菜单动作 | `menu` 选中 `Two` 并触发处理器；未知条目 `not_found` |
| 对话框 | 按“Open Dialog”后可见；dry-run 不关闭；`accept` 关闭并触发 `confirmed`；再次打开后 `cancel` 关闭并触发 `canceled`；对按钮执行 `dialog` 为 `unsupported` |
| 参数边界 | 未知 action、缺 target、`limit=0` 均为 `invalid_params` |

结果：**56 passed / 0 failed**，日志 `%TEMP%\g21-test-4.out`（清理未用局部变量后同构建复跑）。

同构建回归：

| 测试 | 结果 | 关键口径 / 日志 |
|---|---|---|
| G1 | 83 PASS / 0 | 默认 49 / 只读 22 / 写档 38 / 危险 49，`%TEMP%\g21-g1b.out` |
| G2 | 103 PASS / 0 | `product_tool_count=47`，`%TEMP%\g21-g2.out` |
| G3 | 187 PASS / 0 | 写档 37 / 只读 22 / 危险（max T2）37，`%TEMP%\g21-g3e.out` |
| C6 | 3/3 | 只读 12 / 写档 17 / 危险 24（三个新工具都 editor-only） |
| G11 | 44 PASS / 0 | `%TEMP%\g21-reg-g11_workflow.out` |
| G15 | 113 PASS / 0 | `%TEMP%\g21-reg-g15_tilemap.out` |
| G16 | 106 PASS / 0 | `%TEMP%\g21-reg-g16_audio.out` |
| G17 | 112 PASS / 0 | `%TEMP%\g21-reg-g17_material.out` |
| G18 | 31 PASS / 0 | `%TEMP%\g21-reg-g18_logs.out` |
| G19 | 38 PASS / 0 | `%TEMP%\g21-reg-g19_script.out` |
| G20 | 50 PASS / 0 | `%TEMP%\g21-reg-g20.out` |

无引擎校验：`python tools/check.py` → `tool-contracts: OK (47 tools, 12 capabilities)`、`python syntax: OK (28 files)`、`checks: OK`。

## 5. 边界

- **不是视口输入**：不能按屏幕坐标点击/拖拽/框选 2D/3D 视口，也不能模拟 gizmo 拖拽。这些需要 `InputEvent` 注入与视口坐标，留给后续独立工具。
- **不是命令面板替代**：没有 `command.list/run`；菜单项可通过 `editor.ui_act(action="menu")` 触发，编辑器命令可通过菜单按钮/快捷键对应按钮触发。
- **不是截图工具**：`editor.ui_query` 只返回 UI 结构，不返回像素；需要视觉证据时用现有截图工具。
- **不保证 UI 稳定**：绝对路径含 `@EditorNode@...` 等运行时实例名，只在当前进程内稳定；跨进程重开编辑器应重新 `editor.ui_query`。
- **不撤销**：UI 状态变化不进撤销栈；由 UI 触发的场景/资源修改是否可撤销，取决于被触发代码自己是否使用 `UndoRedo`。
- **FileDialog 保护**：`accept` 被拒绝，避免模型绕过路径沙箱覆盖文件；文件写入仍走 `resource.*` / `workspace.apply_patch` / 专用保存工具。

## 6. 打包状态

按用户要求，G21 不生成里程碑发布包。打包冻结，待剩余能力域全部完成并统一验收后再打最终包。
