# 14 · 操作 UX：让 agent 会"点界面"

> 状态：草案（M3 前置设计）
> 上游：`docs/06-tool-surface.md`（工具面与统一参数名）、`docs/07-safety-undo.md`（能力位与撤销）
> 下游：`specs/tools/editor_ui.toml`（本文件定义的 28 个工具契约）
> 本文是**决策文档**：回答"UX 操作到底该怎么实现、为什么不用另一种方式"，不是 API 清单。

---

## 0. 一句话结论

**不要把"模拟鼠标键盘"当作默认手段。** 编辑器里 80% 的界面操作有比模拟输入更稳的入口：要么是编辑器自己的命令系统（命令层），要么是编辑器插件暴露的公开状态接口（状态层）。只有命令层与状态层都覆盖不到的自定义编辑器交互，才允许用输入注入层。

三层按可靠性排序：

| 层 | 机制 | 可靠性 | 覆盖面 | 何时用 |
|---|---|---|---|---|
| L1 命令层 | `EditorCommandPalette::execute_command()` | **最稳**。引擎自己维护的命令表，不依赖窗口位置、不依赖焦点、不依赖布局 | 所有注册过快捷键/命令的编辑器动作（工具模式、视图操作、保存、运行…） | 默认首选 |
| L2 状态层 | `EditorInterface` / `EditorDockManager` / `EditorSelection` / 各编辑器插件的公开 setter | **次稳**。直接改状态，绕开事件分发；但依赖具体类的公开 API 是否存在 | 主屏幕切换、面板开关、相机、选择集、吸附、截图 | L1 没有对应命令，或需要"精确设定值"而非"触发动作" |
| L3 输入注入层 | `Viewport::push_input()` 塞 `InputEvent` | **最强也最脆**。理论上什么都能点，但依赖坐标系、焦点、布局、模态框状态 | 自定义 2D/3D 插件交互、只有鼠标才能触发的视口内操作 | 只在 L1/L2 都无解时使用，且必须带截图验收 |

一句话记忆：**能发命令就别改状态，能改状态就别点鼠标。**

---

## 1. 三层机制的证据与取舍

### 1.1 L1 命令层：编辑器自己有一个"动作总表"

**核心事实：Godot 4.8 的编辑器命令面板本身就是一个可查询、可执行的命令注册表。**

- `EditorCommandPalette` 是一个 `ConfirmationDialog` 子类（`editor/settings/editor_command_palette.h:39`），单例（`:42`）。
- 每条命令是 `struct Command { Callable callable; String name; Ref<Shortcut> shortcut; String shortcut_text; int last_used; }`（`editor/settings/editor_command_palette.h:46-52`），存在 `HashMap<String, Command> commands`（`:78`）。
- 三个关键公开方法：
  - `void get_actions_list(List<String> *p_list) const;`（`editor/settings/editor_command_palette.h:95`）—— 枚举所有命令键；实现在 `editor/settings/editor_command_palette.cpp:208-212`。
  - `void execute_command(const String &p_command_key);`（`editor/settings/editor_command_palette.h:97`）—— **这就是 `command.run` 的真实入口**；实现在 `editor/settings/editor_command_palette.cpp:253-266`，内部是 `commands[p_command_key].callable.callp(nullptr, 0, ret, ce);`（`:261`）。
  - `static EditorCommandPalette *get_singleton();`（`editor/settings/editor_command_palette.h:101`）—— 懒构造单例，实现 `editor/settings/editor_command_palette.cpp:315-320`。

**注意一个坑**：`execute_command` **没有脚本绑定**。`_bind_methods` 只绑了 `add_command`（转到私有的 `_add_command`）与 `remove_command`（`editor/settings/editor_command_palette.cpp:156-159`）。所以从 GDScript 调不到它，但对我们的 C++ agenthost 模块是直接可用的——这反而是好事：入口唯一、不经脚本层。

**命令表里有什么？** 所有通过 `ED_SHORTCUT_AND_COMMAND` 注册的快捷键都会变成一条命令。宏定义在 `editor/settings/editor_command_palette.cpp:358-366`：先 `ED_SHORTCUT(...)` 注册快捷键，再 `add_shortcut_command(...)` 把命令挂进去。命令键**就是快捷键设置路径**，例如：

- `spatial_editor/focus_selection`（CmdOrCtrl+F，`editor/scene/3d/node_3d_editor_plugin.cpp:3665`）→ 对应 `editor_ui.viewport.focus_selection`
- `spatial_editor/tool_select` / `tool_move` / `tool_rotate` / `tool_scale` / `tool_transform`（V/W/E/R/Q，`node_3d_editor_plugin.cpp:3460`、`:3427`、`:3438`、`:3449`、`:3415`）→ 对应 `editor_ui.tool_mode.set`
- `spatial_editor/snap`（Y，`:3578`）、`spatial_editor/vertex_snap`（B，`:3693`）→ 对应 `editor_ui.snap.set`
- `spatial_editor/1_viewport` … `4_viewports`（`:3732-3737`）、`spatial_editor/switch_perspective_orthogonal`（KP_5，`:3662`）、`spatial_editor/focus_aabb`（F，`:3666`）、`spatial_editor/view_grid`（`:3754`）
- `editor/take_screenshot`（Ctrl+F12，`editor/editor_node.cpp:9214`）→ 对应 `editor_ui.screenshot` 的一条备用路径

**顺带纠正一个常见误解**：`ED_SHORTCUT` **已经不是宏**。`editor/settings/editor_settings.h:225` 写着注释 `//not a macro any longer`，下面是函数声明：`Ref<Shortcut> ED_SHORTCUT(const String &p_path, const String &p_name, Key p_keycode = Key::NONE, bool p_physical = false);`（`:236`）、`ED_SHORTCUT_ARRAY`（`:237`）、`ED_SHORTCUT_OVERRIDE`（`:238`）、`ED_GET_SHORTCUT`（`:240`）。唯一还是宏的是 `ED_IS_SHORTCUT`（`:235`）。全仓库搜 `define ED_SHORTCUT` 无匹配。

**一个必须写进实现笔记的细节**：命令层看着最"高层"，但对**快捷键类**命令，它底层仍然是把一个 `InputEventShortcut` 推给编辑器视口。证据是 `register_shortcuts_as_command()`（`editor/settings/editor_command_palette.cpp:268-287`）：

```cpp
Ref<InputEventShortcut> ev;
ev.instantiate();
ev->set_shortcut(shortcut);
add_command(command_name, E.key,
        callable_mp(EditorNode::get_singleton()->get_viewport(), &Viewport::push_input).bind(ev, false),
        shortcut);
```

（`editor/settings/editor_command_palette.cpp:272-275`；`add_shortcut_command` 里是同样的写法，`:291-294`。）

这条证据有三重含义：

1. **往编辑器视口注入事件不是 hack，是引擎自己在用的机制**（L3 的合法性由此成立）；
2. 命令层之所以更稳，不在于它"不注入事件"，而在于它**替我们记住了注入哪些事件、目标是谁、顺序如何**——把不确定性收进了引擎里；
3. 因此 `editor_ui.command.run` 与 `editor_ui.viewport.*` 在底层可能走同一条路，但**接口语义完全不同**：前者说"执行 Focus Selection 这个动作"，后者说"在 (640, 360) 点一下"。前者可重放、可断言，后者不可。

**命令层的边界**：不是所有快捷键都自动进命令表。`register_shortcuts_as_command()` 只处理 `unregistered_shortcuts`（那些在 `EditorCommandPalette` 进入场景树之前就注册的），且唯一调用点是 `editor/editor_node.cpp:1033`。所以 `command.list` 要如实反映"当前时刻真的能执行的命令"，**不许假设某个快捷键一定在表里**。

**同名命令会 `ERR_FAIL`**：`add_command` 对重复键直接 `ERR_FAIL_COND_MSG(commands.has(p_key_name), ...)`（`editor/settings/editor_command_palette.cpp:220-234`），而 `execute_command` 对不存在的键同样 `ERR_FAIL_COND_MSG(!commands.has(...))`（`:253-266`）。所以 `command.run` 的实现必须：**先查表，存在才调**；不存在返回 `not_found`，绝不能把 `ERR_FAIL` 交给用户看。

### 1.1.1 落地的执行阶梯（真机实测后追加）

`ED_SHORTCUT` 只登记快捷键、`ED_SHORTCUT_AND_COMMAND` 才同时注册成命令（见上一节的命令层边界）。于是有一批键**既不在命令面板里、也没有命令名**——3D 工具模式那五个（`spatial_editor/tool_select` 等）与 `spatial_editor/view_grid` 都是这样。对着这种键调 `execute_command` 只会得到"命令不可用"。

所以实现里 `_run_action(key)` 走一条**四级阶梯**，逐级降级、每级都比上一级更接近"模拟输入"：

| 级 | 做什么 | 覆盖哪些键 | headless 可用 |
|---|---|---|---|
| ① | `EditorCommandPalette::execute_command(key)` | 所有 `ED_SHORTCUT_AND_COMMAND` 注册的键 | ✅ |
| ② | 找到**持有同一个 `Shortcut` 对象**的 `BaseButton`，`emit_signal("pressed")` | 有按钮的快捷键（3D 工具模式五档） | ✅ |
| ③ | 找到持有同一个 `Shortcut` 对象的 **`PopupMenu` check 项**，`activate_item(i)` | 只注册在菜单项上的键（`spatial_editor/view_grid`） | ✅ |
| ④ | 把 `Shortcut` 包成 `InputEventShortcut` 塞进 `EditorNode::get_viewport()->push_input(ev, false)` | 兜底 | ❌ 不生效 |

第②③级之所以可靠，是因为它们走的是**用户点那个控件**时走的同一段代码（`pressed` / `id_pressed` 的 connect 目标就是菜单处理器），完全绕开输入系统与焦点。第④级在 headless 下**实测无效**：注入返回成功但状态不变——headless 的主屏幕没有可见的 `shortcut_context`、视口没有焦点，快捷键事件不会被接住。留它只为有界面的构建。

匹配用 **`Ref<Shortcut>` 指针同一性**（`ED_GET_SHORTCUT(key)` 返回的就是当初 `ED_SHORTCUT` 登记、再 `set_shortcut()` 交给控件的那个对象），不是比字符串名字——名字本地化后会变。

**`PopupMenu::activate_item` 不会自己翻转 check 状态**（`scene/gui/popup_menu.cpp:3184-3236` 只 hide + 发 `id_pressed`/`index_pressed`；翻转是处理器做的，`toggle_item_checked` 是另一个 API）。这一点很重要：如果它自己翻转，处理器再按 `!is_checked` 取反就会翻两次、状态回到原点。

### 1.1.2 `applied` 与 `dry_run` 的语义（这两个字段曾经都是错的）

写操作类 UX 工具必须能回答两个问题，且**答案要能独立验证**：

- **`dry_run`（在 `tools.call` 这一层，不在工具参数里）**：回包必须是"**应用之后将会变成的样子**"，而不是当前值。曾经 `snap.set` 的 dry_run 直接回 `current_state`，于是"预演"和"我现在是什么"一模一样，等于没有预演。现在 dry 时会先用 patch 覆写一份状态副本再回报，并额外给 `would_apply: true`。
- **`applied`**：语义是"**真实状态现在就是请求的样子**"，不是"我执行过代码"。曾经它只特判 `snap_enabled`、其它键无条件置 `true`；而 `grid` 走命令时又完全不参与判定，于是出现"回 `applied: false` 但网格其实变了"和"命令返回 true 但状态没变却报 `applied: true`"两种谎话。现在的规则：
  1. 逐项把 patch 与**重新读到的真实状态**比对（浮点用 `Math::is_equal_approx`，容忍 int/float 交叉），任一不匹配就 `applied: false` 并给一条 `设置 X 没有生效：期望 A，实际 B` 的 warning；
  2. 走命令的那部分（如 `grid`）同样要**命令后再读一次真实状态**才敢说成功；
  3. 幂等重设（请求的值已经等于当前值）算 `applied: true`——"状态符合请求"就是成功，哪怕这一轮什么都没动。

这三条合起来才能让 agent 相信回包。`docs/14 §3「可见性即正确性」`说的是"给证据"，这一节说的是"证据必须是被验证过的"。

### 1.1.3 `command.run` 的危险面（实测）

`command.run` 是最强的入口，也是最容易出事的一个：**部分命令会弹出对话框并等用户输入**。实测 `editor/template_generator/generate` 一次弹出 2 个对话框（Project Settings 提示 + 文件选择），headless 下没有窗口可点，命令会一直悬着。

所以：`command.list` 必须是 agent 的**第一步**（80 条命令，形如 `{"key":"editor/save_scene","name":"save scene","shortcut":"Ctrl+S","has_shortcut":true}`），对不确定的命令不要盲试。将来的版本应考虑给命令加风险标注（`destructive`/`opens_dialog`），把确认门挂在 `command.run` 上，而不是让它与"切主屏幕"共用同一条通道。

### 1.2 L2 状态层：直接用公开接口改状态

状态层的可靠性取决于"这个 setter 到底存不存在"。逐个核对的结果（Godot 4.8 master 工作树）：

#### 主屏幕切换 —— 真实入口存在，但绕了一下

- `EditorInterface::set_main_screen_editor(const String &p_name)` **存在但已弃用**，包在 `#ifndef DISABLE_DEPRECATED` 里（`editor/editor_interface.h:133-135`）。实现（`editor/editor_interface.cpp:444-450`）是：
  ```cpp
  EditorDock *dock = EditorNode::get_singleton()->get_editor_main_screen()->get_dock_by_name(p_name);
  ERR_FAIL_NULL_MSG(dock, "The editor name '" + p_name + "' was not found.");
  EditorDockManager::get_singleton()->force_focus_dock(dock);
  ```
- 也就是说，**4.8 里"主屏幕"就是 EditorDock，"切主屏幕"就是"强制聚焦某个 dock"**。这和旧版（主屏幕是 VBoxContainer 里的一堆 Control）完全不同：旧的 `EditorInterface::get_editor_main_screen()` 返回 `VBoxContainer*` 的版本也弃用了（`editor/editor_interface.h:126-128`，实现 `editor/editor_interface.cpp:425-429`）。
- 新的主屏幕类是 `class EditorMainScreen : public DockTabContainer`（`editor/editor_main_screen.h:52`），并且 `virtual void update_visibility() override { show(); } // Never hide main screen.`（`:65`）。它还提供了顺序切换：`void select_next();`（`:78`）、`void select_prev();`（`:79`）。
- 访问入口：`static EditorMainScreen *get_editor_main_screen() { return singleton->editor_main_screen; }`（`editor/editor_node.h:784`，public）。

→ `editor_ui.main_screen.switch` 的两条合法实现：`force_focus_dock(dock)`（按名字，推荐）或 `select_next/select_prev`（按顺序翻页，即 `properties.strategy`）。

#### 面板开关 —— 公开 API 齐全

`EditorDock`（`editor/docks/editor_dock.h:40`，`class EditorDock : public MarginContainer`）自带：`void open();`（`:120`）、`void make_visible();`（`:121`）、`void close();`（`:123`）、`bool is_dock_open()`（`:124`）。

`EditorDockManager`（`editor/docks/editor_dock_manager.h`）提供批量与聚焦语义：`get_singleton()`（`:133`）、`get_dock_container(int)`（`:135`）、`get_dock_by_name(const String&)`（`:136`）、`set_dock_enabled`（`:155`）、`close_dock`（`:156`）、`open_dock(EditorDock*, bool p_set_current = true)`（`:157`）、`focus_dock`（`:158`）、`force_focus_dock`（`:159`，注释明确写着 `// Ignore can_switch_dock().`）、`set_docks_visible(bool)`（`:162`）、`are_docks_visible()`（`:163`）。

**坑**：`LocalVector<EditorDock *> all_docks;`（`editor/docks/editor_dock_manager.h:100`）是 private，没有公开的"枚举所有面板"方法。`editor_ui.dock.list` 的实现只能：遍历 `get_dock_container(slot)` 的子节点并转成 `EditorDock*`，或从 `EditorNode::get_singleton()->get_gui_base()`（`editor/editor_node.h:1006`，public）向下走 Control 树收 `EditorDock`。后者更省事也更稳（不怕槽位重排）。

#### 相机 —— 状态层最好的例子：一对 get_state/set_state

`Node3DEditorViewport`（`editor/scene/3d/node_3d_editor_viewport.h:146`）公开了：

- `void set_state(const Dictionary &p_state);`（`:562`）、`Dictionary get_state() const;`（`:563`）
- `void focus_selection();`（`:570`）、`void focus_aabb();`（`:571`）
- `Vector3 get_ray_pos(const Vector2 &p_pos) const;`（`:566`）、`Vector3 get_ray(const Vector2 &p_pos) const;`（`:567`）、`Point2 point_to_screen(const Vector3 &p_point);`（`:568`）
- `SubViewport *get_viewport_node()`（`:578`）、`Camera3D *get_camera_3d()`（`:579`）、`Control *get_surface()`（`:580`）

`get_state()` 的实现在 `editor/scene/3d/node_3d_editor_viewport.cpp:5329` 起，返回的字典键就是相机的完整描述：

| 键 | 行 | 含义 |
|---|---|---|
| `position` | `:5331` | 聚焦点世界坐标 `Vector3` |
| `x_rotation` | `:5332` | 俯仰角 |
| `y_rotation` | `:5333` | 偏航角 |
| `distance` | `:5334` | 相机到聚焦点距离（等价"缩放"） |
| `orthogonal` | `:5336` | 是否正交投影 |
| `view_type` | `:5337` | 视图类型（正/背/左/右/俯/仰/透视…） |
| `display_mode` / `gizmos` / `grid` / `listener` / `lock_rotation` 等 | `:5355-5369` | 显示与音频开关 |

对应的 `set_state` 在 `editor/scene/3d/node_3d_editor_viewport.cpp:5170`。**所以"读相机/写相机"在 3D 侧不需要任何注入或猜测，直接读写这对字典即可。** 这是三层里最干净的一段。

`Node3DEditor` 侧（`editor/scene/3d/node_3d_editor_plugin.h`）另有一层"编辑器级"状态：`Dictionary get_state() const;`（`:487`）、`void set_state(const Dictionary &p_state);`（`:488`），键包含 `snap_enabled`（实现 `editor/scene/3d/node_3d_editor_plugin.cpp:356`）、`translate_snap`（`:358`）、`rotate_snap`（`:359`）、`scale_snap`（`:360`）、`local_coords`（`:362`）、`preserve_children_transform`（`:363`）、`fov/znear/zfar`（`:393-395`）、`viewport_mode`（`:380`）、`show_grid`（`:391`）等；`set_state` 在 `:434` 起逐键回写（`:437-459` 处理吸附与坐标空间）。→ `snap.set` 就走这里，**不需要**去点 Configure Snap 对话框。

#### 工具模式 —— 3D 侧**没有**公开 setter，这是状态层的一个真实缺口

- `Node3DEditor` 只暴露了读：`ToolMode get_tool_mode() const { return tool_mode; }`（`editor/scene/3d/node_3d_editor_plugin.h:457`）。**没有** `set_tool_mode`。
- `tool_mode` 这个字段只在三处被写：`_menu_item_pressed(int p_option)` 内部 `tool_mode = (ToolMode)p_option;`（`editor/scene/3d/node_3d_editor_plugin.cpp:824`）、标尺分支（`:1078`）、以及 `set_state`（因为 `get_state` 并不导出 `tool_mode`，所以 `set_state` 这条路也补不上——它只管吸附/FOV/视口数）。
- 每个工具按钮的 `pressed` 信号都连到 `_menu_item_pressed` 并 bind 了 `MENU_TOOL_*`（`editor/scene/3d/node_3d_editor_plugin.cpp:3414`、`3426`、`3437`、`3448`、`3459`、`3473`、`3482`、`3496`、`3506`、`3516`、`3526`）。而 `_menu_item_pressed` 是 private（声明 `editor/scene/3d/node_3d_editor_plugin.h:261`，位于 `:102` 起的 private 段内，public 段到 `:438` 才恢复）。

→ **`editor_ui.tool_mode.set` 在 3D 侧只能走命令层**（发 `spatial_editor/tool_select` 之类的命令）。这也正是它排进 MVP 的原因：它证明"命令层是必需的，不是锦上添花"。

对照：**2D 侧反而有公开 setter** —— `void set_current_tool(CanvasItemManipulator::Tool p_tool);`（`editor/scene/canvas_item_editor_plugin.h:486`），配套 `CanvasItemManipulator::Tool get_current_tool()`（`:485`）。工具枚举在 `scene/debugger/canvas_item_manipulator.h:49` 起：`TOOL_SELECT`、`TOOL_SCENE_PAINT`、`TOOL_LIST_SELECT`、`TOOL_MOVE`、`TOOL_SCALE`、`TOOL_ROTATE`、`TOOL_EDIT_PIVOT`、`TOOL_PAN`、`TOOL_RULER`、`TOOL_MAX`（`:50-59`），`set_tool`（`:255`）、`get_tool`（`:267`）。

即：**同一个"切工具模式"工具，3D 走 L1、2D 走 L2**。工具面必须能表达这种差异（`filter.space`），实现里也必须分叉——这是 `editor_ui.tool_mode.set` 的 `notes` 里写明的。

#### 选择集 —— 只有"增删"，没有"整体设置"

`EditorSelection` 定义在 `editor/editor_data.h:278`（`class EditorSelection : public Object`），公开方法：

- `void add_node(Node *p_node);`（`:305`）、`void remove_node(Node *p_node);`（`:306`）、`bool is_selected(Node *p_node) const;`（`:307`）、`void clear();`（`:325`）、`void update(bool p_deferred = true);`（`:324`）
- 读：`get_top_selected_node_list()`（`:329`）、`get_top_selected_nodes()`（`:331`）、`get_full_selected_node_list()`（`:334`）、`get_selected_nodes()`（`:336`）、`HashMap<ObjectID, Object*> &get_selection()`（`:338`）

**没有 `set_selection(Vector<Node*>)` 这样的单一入口** → `selection.set` 的实现是"`clear()` + 逐个 `add_node()`"，并且要注意每次 `add_node` 都可能触发 `selection_changed` 信号（`_emit_change()` 见 `:299`、`emitted` 标志见 `:287`，它是为"一帧内不重复发信号"设计的）。别在循环里逐次刷新面板——先攒齐再统一 `update()`。

#### 撤销管理器 —— 存在，签名如下

`EditorUndoRedoManager`（`editor/editor_undo_redo_manager.h`）：`UndoRedo *get_history_undo_redo(int p_idx) const;`（`:86`）、`create_action(...)`（`:92`）、`add_do_method`（`:98`）、`add_undo_method`（`:109`）、`add_do_property`（`:122`）、`add_undo_property`（`:123`）、`bool is_committing_action() const;`（`:128`）、`clear_history(int p_idx = INVALID_HISTORY, bool p_increase_version = true);`（`:134`）、`int get_current_action_history_id();`（`:144`）。经 `EditorInterface::get_editor_undo_redo()`（`editor/editor_interface.h:112`）拿到。

#### `get_editor_viewport_3d` / `get_editor_viewport_2d` —— **两个都存在**

任务要求逐个核对，结论：

| 方法 | 是否存在 | 声明 | 实现 | 返回什么 |
|---|---|---|---|---|
| `get_editor_viewport_2d()` | **存在** | `editor/editor_interface.h:130` | `editor/editor_interface.cpp:435-437` → `return EditorNode::get_singleton()->get_scene_root();` | `SubViewport*`（2D 场景的渲染目标） |
| `get_editor_viewport_3d(int p_idx = 0)` | **存在** | `editor/editor_interface.h:131` | `editor/editor_interface.cpp:439-442`，先 `ERR_FAIL_INDEX_V(p_idx, static_cast<int>(Node3DEditor::VIEWPORTS_COUNT), nullptr);` 再 `return Node3DEditor::get_singleton()->get_editor_viewport(p_idx)->get_viewport_node();` | `SubViewport*`（第 idx 个 3D 视口的渲染目标） |

两者都在 `_bind_methods` 里绑定了（`editor/editor_interface.cpp:894`、`:895`，后者带 `DEFVAL(0)`），所以脚本侧也能拿到。

注意区分两个"3D 视口"概念：`get_editor_viewport_3d()` 返回的是 **`SubViewport*`（渲染目标，可截图）**；而我们要操作相机/焦点时需要的是 **`Node3DEditorViewport*`（外层 Control，带 `focus_selection()` 与 `get_state()`）**，得经 `Node3DEditor::get_editor_viewport(int p_idx)`（`editor/scene/3d/node_3d_editor_plugin.h:537-540`）拿，再 `.get_camera_3d()`（`node_3d_editor_viewport.h:579`）。**这两个不是一个东西，实现时最容易写错。**

#### 视口布局（1/2/3/4 分屏）

`Node3DEditorViewportContainer`：`void set_view(View p_view);`（`editor/scene/3d/node_3d_editor_viewport.h:612`）、`View get_view();`（`:613`），`enum View { VIEW_USE_1_VIEWPORT, ..., VIEW_USE_4_VIEWPORTS }`（`:591-598`）。这一条本文档没做成独立工具（28 个工具里已被挤出），但命令层有等价物（`spatial_editor/1_viewport`..`4_viewports`，`editor/scene/3d/node_3d_editor_plugin.cpp:3732-3737`），需要时可走 `command.run`。

#### 菜单枚举 —— 只能靠遍历 GUI 树

`Vector<PopupMenu *> main_menu_items;`（`editor/editor_node.h:743`）与 `MenuButton *main_menu_button`（`:352`）、`file_menu/project_menu/debug_menu/settings_menu/help_menu/tool_menu`（`:356-361`）**全是 private**（`protected:` 在 `:755`）。公开的只有 `Control *get_gui_base()`（`:1006`）和 `PopupMenu *get_export_as_menu()`（`:1042`）。

→ `editor_ui.menu.list` 的实现路径：从 `get_gui_base()` 向下遍历 Control 树，收集 `MenuButton` 与 `PopupMenu`，读它们的 item 文本/快捷键/勾选/禁用状态。**这是"反射"而非"状态层"**，但仍是纯只读、无副作用，所以列入 T1。

### 1.3 L3 输入注入层：合法但必须设门槛

**引擎侧的设施齐全：**

- `Input::parse_input_event(RequiredParam<InputEvent> p_event);`（`core/input/input.h:417`）—— 走完整输入管线（含事件缓冲与 `flush_buffered_events()`，`:505`）。
- `Viewport::push_input(RequiredParam<InputEvent> p_event, bool p_local_coords = false);`（`scene/main/viewport.h:635`）—— 直接投递给某个视口，不经过全局输入状态。
- `Viewport::push_unhandled_input(...)`（`scene/main/viewport.h:637`）—— 跳过 `_input` 阶段。

**编辑器自己在用 `push_input`**：命令面板把 `InputEventShortcut` 推到 `EditorNode::get_singleton()->get_viewport()`（`editor/settings/editor_command_palette.cpp:275` 与 `:294`）。这既证明了可行性，也给出了**推荐的目标视口**：编辑器主 viewport，而不是游戏视口。

**但注意**：`editor/` 目录里**没有任何一处直接调用 `push_input(...)`**（grep `push_input\(` 在 `editor/` 下无匹配）——所有出现都是 `callable_mp(..., &Viewport::push_input)` 被 bind 进命令。含义很明确：**引擎作者自己也只在"把快捷键变成命令"这一个场景用了注入，没有拿它当通用 UI 驱动手段**。我们不应比引擎作者更激进。

**为什么不用"模拟系统级鼠标键盘"（`Input::parse_input_event` 造键鼠事件、或 OS 级注入）？**

1. **依赖焦点**：系统级事件落到哪个窗口由 OS 决定。agent 跑的时候用户可能切走了窗口，事件就打到别处。
2. **依赖布局**：任何面板宽度变化、DPI 缩放、主题变化都会让写死的坐标失准。
3. **不可断言**：注入"点击 (640,360)"之后，唯一能确认"点到了什么"的方式是截图比对；而 L1/L2 的返回值本身就是可断言的（`before/after`、`command executed`）。
4. **污染全局输入状态**：`parse_input_event` 会改变 `Input` 的按键/鼠标状态（`is_key_pressed()` 之类），可能让编辑器进入"某个键一直按着"的状态。

**L3 的门槛（写进实现规范）：**

- 只能在 `viewport.*` 的四个注射类工具里用（`click_at` / `drag` / `gizmo_drag` / `box_select`），**不许**用于点菜单、点面板按钮——那些有 L1/L2 入口。
- 目标视口必须是"编辑器自己的 viewport"，坐标必须显式声明坐标系（见 §2）。
- 每次注入必须成对（按下+释放），异常路径要保证释放，绝不留悬挂按键状态。
- 必须带 `snapshot_after` 或截图返回，否则视为未完成（见 §3）。
- 必须串行：同一时刻只允许一个注入序列在执行（`busy`），否则两个 drag 交错会产生谁也没预期的结果。

**关于"自己造事件通道"**：不需要也不应该。UX 工具的事件回传走既有的 agent 线协议（`docs/05-protocol.md`），而"向编辑器塞事件"本身就只是内存里的函数调用。附带一条与本层无关但容易被问到的证据：真要自建网络通道，引擎里连 WebSocket 服务端握手都是现成的（`modules/websocket/websocket_peer.h:84` 的 `accept_stream`、`modules/websocket/wsl_peer.h:145` 的实现、`modules/websocket/wsl_peer.h:125` 的 `_do_server_handshake`）——所以"通道"从来不是难点，**难点是"操作是否可断言"**，这正是本文档要解决的。

### 1.4 三层的选用决策树

```
要做一件事
├─ command.list 里有对应命令吗？
│   ├─ 有 → 用 command.run（L1）。完。
│   └─ 没有 ↓
├─ 有没有公开 setter / get_state-set_state？
│   ├─ 有 → 用状态层（L2）：main_screen.switch / dock.toggle / snap.set /
│   │        viewport.camera.set / focus_selection / selection.set
│   └─ 没有 ↓
├─ 是不是"视口内的鼠标交互"（点视口里的东西、拖 gizmo、框选）？
│   ├─ 是 → 用 L3（viewport.click_at / drag / gizmo_drag / box_select）
│   │        且必须带截图/snapshot 验收
│   └─ 不是 → 说明这个 UI 既没命令也没接口，
│            先补一个编辑器插件接口（这才是一次性成本），不要用坐标硬编码糊过去
└─ 不管走哪层：写操作必须留下"人看得见的变化"证据（§3）
```

---

## 2. 坐标与坐标系

UX 操作最容易错的地方不是"点不中"，而是"点错了空间"。

### 2.1 三个空间

| 名称 | 参数写法 | 原点 | 单位 | 用途 |
|---|---|---|---|---|
| 屏幕坐标 | `properties.screen_position = [x, y]` | 编辑器主窗口左上角 | 像素 | 点菜单、点工具栏、点对话框按钮 |
| 视口坐标 | `properties.viewport_position = [x, y]` 或 `coordinate_space: "viewport"` | 该视口 Control 左上角 | 像素 | 在某个 3D/2D 视口里点物体、框选 |
| 世界坐标 | `properties.world_position = [x, y, z]` | 场景原点 | 米（3D）/ 画布单位（2D） | 说"把相机对准 (0,2,0)"、"点世界坐标这个位置对应的屏幕点" |

**为什么坐标不进"统一 12 参数名"**：`docs/06-tool-surface.md` §2 的 12 个名字是跨域通用的（handle/path/name/…），而坐标是 UX 域专用、且三种空间语义必须区分。**折中方案**：坐标一律挂在 `properties` 这个统一参数名下的具名键里（`screen_position` / `viewport_position` / `world_position`），既不发明新的顶层参数名，又能把空间写清楚。`editor_ui.toml` 头注释里已声明这条约定。

### 2.2 空间之间怎么换算

**3D 世界 → 屏幕**（把世界点变成可点击的像素）：

- `Point2 Camera3D::unproject_position(const Vector3 &p_pos) const;`（`scene/3d/camera_3d.h:171`）
- 安全版：`bool safe_unproject_position(const Vector3 &p_pos, Point2 &r_result) const;`（`scene/3d/camera_3d.h:172`）—— **优先用这个**，它会处理"点在相机背后"的情况
- 背后判断：`bool is_position_behind(const Vector3 &p_pos) const;`（`scene/3d/camera_3d.h:173`）
- 编辑器侧还有一层现成的：`Point2 point_to_screen(const Vector3 &p_point);`（`editor/scene/3d/node_3d_editor_viewport.h:568`）

**屏幕 → 3D 世界**（把点击变成射线）：

- `virtual Vector3 project_position(const Point2 &p_point, real_t p_z_depth) const;`（`scene/3d/camera_3d.h:174`）
- `virtual Vector3 project_ray_origin(const Point2 &p_pos) const;`（`scene/3d/camera_3d.h:169`）
- `virtual Vector3 project_ray_normal(const Point2 &p_pos) const;`（`scene/3d/camera_3d.h:168`）
- 编辑器侧的封装：`Vector3 get_ray_pos(const Vector2 &p_pos) const;`（`editor/scene/3d/node_3d_editor_viewport.h:566`）、`Vector3 get_ray(const Vector2 &p_pos) const;`（`:567`）

**为什么 `project_position` 要带 `p_z_depth`**：屏幕点只定了一条射线，深度必须外部指定（3D 里没有"一个屏幕点对应一个世界点"这回事）。所以 `viewport.click_at` 的语义只能是"点屏幕某处"，**不能**承诺"选中某个世界坐标的物体"——要那种语义请用 `selection.set` 或 `gizmo_drag`。

**相机变换**：`Transform3D get_camera_transform() const;`（`scene/3d/camera_3d.h:165`）。视口尺寸：`Rect2 get_visible_rect() const;`（`scene/main/viewport.h:551`）。

### 2.3 硬规则：坐标必须自带空间标签

- 任何带坐标的参数，**不写 `coordinate_space` 就不许拿默认值糊过去**：`click_at` / `drag` / `box_select` 的 `properties.coordinate_space` 缺省是 `"screen"`（因为"点界面"最常见），但 `notes` 里必须写明；`gizmo_drag` 则一律用 `world_position` 语义。
- 返回里凡是回显坐标的字段，必须带同样的空间标签（例如 `{"from": {"space": "screen", "xy": [640, 360]}}`），不许裸给两个数字。
- 2D 的"世界坐标"是画布坐标，经 `Transform2D get_canvas_transform() const;`（`editor/scene/canvas_item_editor_plugin.h:458`）与视图偏移 `Point2 get_view_offset() const;`（`:491`）、`double get_zoom() const;`（`:490`）换算。**2D 与 3D 的换算路径不同，工具必须区分 `filter.space`。**

---

## 3. 可见性即正确性

### 3.1 原则

**UX 操作的验收标准是"人能看见变化"，不是"函数返回 0"。** 因此定为硬规则：

> **每一个 UX 写操作（T2/T3）必须返回操作后的证据：截图（小图 `base64`、大图 `__bin__`）或状态快照（`snapshot_after`）。两者都没有的写操作，一律视为未完成。**

理由：UX 层没有"数据层的真值"可对。`scene.node.set` 可以回读属性证明成功；`dock.toggle` 之后"面板到底开没开"只能靠看。如果不强制证据，agent 会陷入"我调了，它返回 OK，但界面没动"的静默失败——这是 agent 最容易撒的谎。

### 3.2 截图怎么做（核实结论）

**结论一：`EditorInterface` 没有公开的"返回 Image"的截图方法。** 逐条看过 `editor/editor_interface.h:97-224` 的全部方法声明，没有 screenshot 类入口。（所以 `render.screenshot` 工具在 spec 里只能靠实现侧另修路径，见 `specs/tools/resource.toml:225-261`。）

**结论二：真正可用的路径是 `Viewport::get_texture()->get_image()`，编辑器自己也这么写。** 证据：

- 通用能力：`Ref<ViewportTexture> get_texture() const;`（`scene/main/viewport.h:575`）
- 3D 视口取图：`editor/editor_node.cpp:2361`
  ```cpp
  img = Node3DEditor::get_singleton()->get_editor_viewport(0)->get_viewport_node()->get_texture()->get_image();
  ```
- 整个编辑器窗口取图（最完整的一份参考实现，`EditorNode::_save_screenshot`，`editor/editor_node.cpp:4146-4165`）：
  ```cpp
  Viewport *viewport = get_viewport();                                  // :4147
  Ref<ViewportTexture> texture = viewport->get_texture();               // :4149
  Ref<Image> img = texture->get_image();                                // :4151
  // HDR 2D 需要转回 sRGB（:4153-4158）
  Error error = img->save_png(p_path);                                  // :4159
  ```

**结论三：`editor_ui.screenshot` 的实现方式**

1. 取 `EditorNode::get_singleton()->get_viewport()` 的 texture（整窗）或 `Node3DEditor::get_editor_viewport(idx)->get_viewport_node()` 的 texture（单视口，`node_3d_editor_plugin.h:537-540` + `node_3d_editor_viewport.h:578`）。
2. `get_image()` 拿 `Image`。
3. 若开了 HDR 2D，必须做 `linear_to_srgb()`（照 `editor_node.cpp:4155-4157` 的判断方式：`RenderingServer::get_singleton()->viewport_is_using_hdr_2d(viewport->get_viewport_rid())`）。
4. 走协议二进制旁路（`__bin__` 流 id，见 `docs/05-protocol.md` §12）回传，**不要 base64 塞 JSON**（`docs/08-performance.md` §5 明令禁止大块 base64）。
5. 若要标注点击点，在 `Image` 上画标记（或用 2D Overlay 画在临时 viewport），标注信息随图返回。

**注意**：`EditorNode::_save_screenshot` 与 `_request_screenshot` 都是 private（声明见 `editor/editor_node.h:572-575`），**不能直接调**——只能复用它的实现思路。同理 `screenshot_timer` 也是 private（`editor/editor_node.h:365`）。这里容易踩的坑是"看起来有个现成函数"，实际上要重写 15 行。

**另一条可用但绕的路径**：菜单命令 `editor/take_screenshot`（`editor/editor_node.cpp:9214` 注册，菜单项 `:8295`）——它会把 PNG 存到 `user://` 并（默认）打开文件管理器。**不适合 agent**：多一次磁盘写、还会弹系统窗口。留作"人工排障"手段。

### 3.3 状态快照怎么做

`editor_ui.state.snapshot` 是所有 `*_after` 的公共实现，聚合：

- 主屏幕：`EditorNode::get_singleton()->get_editor_main_screen()`（`editor/editor_node.h:784`）的名字/当前 tab
- 面板：`EditorDockManager::get_singleton()->are_docks_visible()`（`editor/docks/editor_dock_manager.h:163`）+ 每个 dock 的 `is_dock_open()`（`editor/docks/editor_dock.h:124`）
- 工具模式/吸附：`Node3DEditor::get_tool_mode()`（`node_3d_editor_plugin.h:457`）+ `is_snap_enabled()`（`:462`）+ `get_*_snap()`（`:465-467`）；2D 用 `CanvasItemEditor::get_current_tool()`（`canvas_item_editor_plugin.h:485`）
- 相机：每个视口的 `get_state()`（`node_3d_editor_viewport.h:563`）
- 选中：`EditorSelection::get_selected_nodes()`（`editor/editor_data.h:336`）
- 对话框：见 §4
- 脏标记：`EditorInterface::get_unsaved_scenes()`（`editor/editor_interface.h:190`）

**成本**：这是纯读，单帧内完成，远低于 `docs/08-performance.md` 的主线程预算（每帧工具总耗时 p50≤1ms / p99≤4ms / 上限 8ms；配额 `main_thread_budget_us_per_frame = 4000` 见 `specs/capabilities.toml` 的 `[quotas]`）。**所以没有理由不给证据。**

---

## 4. 风险表

| 风险 | 现象 | 机制 | 对策（硬性） |
|---|---|---|---|
| **模态框吞事件** | 注入的点击"没反应"；命令"执行了但没效果" | 有独占窗口（exclusive）时，事件被它吃掉 | 每次注入超时后先 `dialog.list`，按 `blocking_hint` 找拦路框；要么 `dialog.accept`、要么 `dialog.cancel`，**不许盲目重试注入** |
| **默认对话框让 agent 卡死** | 工具调用长时间不返回 | 引擎的确认对话框是**异步**的：`popup_*` 立即返回，结果靠 `confirmed`/`canceled` 信号（`scene/gui/dialogs.cpp:434-435`）；agent 若同步等用户点，就永远等下去 | dialog 类工具**必须** `async = true` + 必须有 `timeout_ms` + 必须可通过 `dialog.cancel` 取消。三者缺一即不合规 |
| **对话框语义不清就点确定** | 覆盖了文件、丢了未保存修改 | `AcceptDialog` 的确定按钮是通用入口（`scene/gui/dialogs.h:108` `get_ok_button()`；`set_text` `:119`） | `dialog.accept` 在判定 `destructive` 时**必须**要 `confirm_token`（协议级 `-32012`，见 `docs/07-safety-undo.md`）。判定依据见下 |
| **独占窗口没有边界** | 多个 exclusive 窗口叠着，事件投递目标不确定 | `Window::set_exclusive`（`scene/main/window.h:385`）、`is_exclusive`（`:386`）、`popup_exclusive*`（`:444-448`） | `dialog.list` 必须返回 `exclusive` 字段与层级；同时存在 >1 个 exclusive 时直接报 `precondition_failed`，要求人工介入 |
| **主线程预算爆掉** | 编辑器假死、用户强杀、工程可能没保存 | 预算见 `docs/08-performance.md`：主线程单帧工具总耗时 p50≤1ms / p99≤4ms / 上限 8ms；超过 4ms 必须分片 | 截图（GPU 回读）、拖拽（多帧注入）、命令（可能弹框）一律 `async = true` 走分片任务，每帧只做一小段 |
| **注入留下悬挂按键** | 编辑器以为某个键一直按着；后续快捷键全错 | 按下事件已投递、释放事件因超时/异常没投 | 注入序列必须 RAII：析构/超时路径强制补一个释放事件；`drag` 的 `steps` 中间事件丢失时整段回滚并报 `timeout` |
| **坐标失准** | 点到别处，误触危险按钮 | 布局/DPI/主题变化 | 坐标必须来自"刚取到的 snapshot/截图"，不允许在多次调用之间缓存坐标；`screenshot` 返回的 `width/height` 用于校验 DPI 是否变化 |
| **重试放大副作用** | 一次点击变成两次（比如"删除"点了两下） | 超时后自动重试 | **超时不自动重试**。返回值里给 `snapshot_after`，由调用方判断"有没有生效"再决定 |
| **非阻塞通知被当成对话框** | 找不到"对话框"却什么都点不动 | 编辑器的轻量提示走 `EditorToaster`，不是 Window | `EditorToaster::get_singleton()->popup_str(...)`（`editor/gui/editor_toaster.h:117`，单例 `:114`）是非阻塞的，`dialog.list` **不应**把它算作对话框；`dialog.list` 只收 `Window` 子类 |
| **私有菜单/面板结构变动** | 升级引擎后 `menu.list` 崩 | 走 GUI 树遍历（§1.2 末） | 遍历必须做类型判断 + 空指针检查 + 深度上限；找不到条目返回空列表而非报错 |

### 4.1 `destructive`（破坏性）判定规则

对话框被判定为破坏性，必须同时满足"**是不可逆操作**"或"**覆盖既有数据**"之一：

1. 按钮文字匹配覆盖类语义（`Overwrite` / `Replace` / `Discard` / `Delete`）——多语言下用 `TTR` 之后的文本匹配会有翻译问题，**改判据**：对话框由引擎的 `ConfirmationDialog` 构造（`scene/gui/dialogs.h:132`）且调用处传了 `show_save_accept`（`editor/editor_node.h:998`）或 `show_warning`（`:999`）两条路径之一；
2. 对话框正文包含未保存修改提示（`EditorInterface::get_unsaved_scenes()` 非空，`editor/editor_interface.h:190`）；
3. 对话框内部含文件路径输入框且目标 `path` 已存在（对应 `docs/07-safety-undo.md` 的 `fs.write target_exists` 规则）。

判不出来时**默认按破坏性处理**（宁可多要一次确认，不可少要）。

### 4.2 落地状态（2026-11-16 真机实测）

**`command.list` / `command.run` 已带风险分级**：

| 字段 | 含义 |
|---|---|
| `risk` | `safe` / `opens_dialog` / `destructive` |
| `risk_source` | `table`（命中 27 条人工核对表）/ `heuristic`（按命令键子串猜，**不可全信**） |
| `risk_why` | 人能读一句话理由，进日志用 |

真机 80 条命令实测分布：`safe 40 / opens_dialog 26 / destructive 14`；
`risk_source`：`table 27 / heuristic 53`。`filter.risk=<值>` 可筛，非法值回 `-32602`。

**两条拦截必须分开（这里踩过真坑）**：

| 风险 | 返回 | 客户端怎么过 | 为什么不能混 |
|---|---|---|---|
| `destructive` | `-32012 confirmation_required` + `confirm_token` | 带 `params.confirm = token` 重发 | 不可逆动作要**用户**签字 |
| `opens_dialog` | `-32011 precondition_failed` + `fix` | 带 `allow_risk = true`（**顶层参数**，不在 `properties` 里） | 缺的是一个**参数**，不是签字 |

若让 `opens_dialog` 也回 `-32012`，dispatcher 会因为拿不到 `data.confirm_request`
判成"工具实现错误"（`-32603`）；而且签了 token 就绕过了 `allow_risk` 的本意——
等于让调用方自己签字放行一个会卡住编辑器的动作。

**风险表的一条不变量**：表里的键必须**真实存在于命令面板**。
实测踩过：`editor/download_project_source` 在上游 `editor/editor_node.cpp:9205` 确实
用 `ED_SHORTCUT_AND_COMMAND` 注册了，但它从没被刷进面板（面板只有 80 条），
于是 `command.run` 永远到不了——这条已从表里删掉并留注释说明。
**加新条目时必须先用真机 `command.list` 核对键名存在**，否则就是死配置。

### 4.3 T3 输入注入的落地口径

四个 `editor_ui.viewport.*`（`click_at` / `drag` / `gizmo_drag` / `box_select`）
与 `editor_ui.dialog.accept` 都是 `tier=T3`、能力位 `editor.ui.input` /
`editor.ui.dialog`（danger 组），**默认档与写档都看不到**，必须
`--agent-allow-danger` 启动（实测：危险档 24 个能力位 / 102 个工具；只读档 7 / 33）。

四条实现事实：

1. **坐标必须先过视口矩形**。越界回 `-32602` + `data.viewport_rect{x,y,w,h}` +
   `data.got{x,y}` + 可照抄 `fix`，**不夹取**——夹取会让 agent 以为点到了它想点的地方。
   真机实测：headless 的 3D 视口只有 279×73，点名 `[100,100]` 就被正确拒了。
2. **`dry_run` 只回事件序列**（`events` + `would_affect`），一个事件都不发。
   实测 `drag steps=6` → 8 条（press + 6 motion + release），布局与真执行同源。
3. **真执行后必须回读**：`selection_before/after`（3D 另给 `camera`），
   `applied` 由"可观测状态是否真的变了"决定；没变就回 `applied=false` + 一条
   warning，**不谎报成功**。
   2026-11-17 真窗口实测（1278×842，危险档）：`click_at [60,270]` →
   `applied=true`、选中 `/root/Main/Box2`；`drag [60,270]→[180,270] steps=8` →
   `applied=true handled=true`；`box_select [4,4]→[1270,830]` → `applied=true`。
   注意框选要**从空白处按下**：按下就落在物体上时引擎把它当"点中并拖动物体"，
   不会进框选分支（实测该组合回 `applied=false`）。
   那次修的是坐标：事件计划里坐标存成 `Array`，读取点写成 `Vector2(plan[key])`
   ——Variant(Array)→Vector2 是非法转换、静默给 `(0,0)`，于是所有事件都落在窗口
   左上角。详见 `docs/16-gotchas.md` §7.37。
4. **位移小于 2 px 的 `drag` 直接拒（`-32602` + `data.min_travel`）**。
   引擎侧的拖拽阈值在 4 px 上下，低于它的 press→motion→release 只会被当成一次点击；
   之前不拦，回包说"拖了"、场景却一点没动——谎报成功是最坏的失败。
   要点击就明说用 `click_at`，别用 0 位移的 `drag` 表达。

`duration_ms` 只回显不产生真实时长（主线程禁 sleep 等帧），`steps` 才是有效旋钮；
`busy` 这个错误码目前没有落点（串行化属于调度层，`ToolContext` 里没有并发闸门）。

---

## 5. 与撤销栈的关系（硬规则）

### 5.1 规则

> **只有"改变场景/资源数据"的 UX 操作才进 UndoRedo。改变"看的方式"的操作一律不进。**

| 操作 | 进 UndoRedo？ | 理由 |
|---|---|---|
| `viewport.gizmo_drag`（拖动节点变换） | **必须进** | 改了节点 Transform3D |
| `viewport.drag`（若命中 gizmo / 拖动物体） | **必须进**，且返回 `undo_seq` | 同上；若只移动了相机则 `undo_seq = null` |
| `selection.set` / `selection.add` / `viewport.box_select` | **不进** | 选中不是场景数据；Godot 自身的选中也不 undoable（`EditorSelection` 无 undo 相关接口，`editor/editor_data.h:278-341`） |
| `viewport.click_at`（纯点击、未改数据） | **不进** | 无数据变更 |
| `viewport.camera.get/set` / `zoom` / `focus_selection` | **不进（严禁）** | 移动相机不是编辑动作。若进栈，用户按 Ctrl+Z 会"退回上一个视角"，撤销栈被彻底污染 |
| `main_screen.switch` / `dock.toggle` | **不进（严禁）** | 界面布局偏好，不是工程数据 |
| `tool_mode.set` / `snap.set` | **不进** | 编辑器设置/偏好 |
| `command.run` | **不进外层包装** | 命令内部大多自己 `create_action`（`editor/editor_undo_redo_manager.h:92`）。外面再包一层会变成"一次 Ctrl+Z 只退一半"，比不进更糟。命令自己产生的 action 由命令负责 |
| `dialog.accept` / `dialog.cancel` | **不进** | 对话框是流程控制；它内部触发的动作（保存/删除）由那些动作自己决定 |

### 5.2 为什么这条要写成硬规则

撤销栈是用户对"我刚才做了什么"的唯一记忆。把视角移动、面板开关混进去，等于把这份记忆稀释成噪声——用户按十次 Ctrl+Z 才退回到真正的误操作，中间九次都在原地打转。反过来，如果 `gizmo_drag` 不进栈，用户拖动了一堆节点然后 Ctrl+Z 什么也没发生，那是更严重的失信。

因此实现层面要求：

1. **凡 `undo = true` 的工具，必须走 `EditorUndoRedoManager::create_action()`（`editor/editor_undo_redo_manager.h:92`）建 action，用 `add_do_method`（`:98`）/`add_undo_method`（`:109`）显式写逆操作**——Godot 的 UndoRedo **不会**自动求逆（`docs/07-safety-undo.md` §2 的逆操作表就是为此存在的）。
2. `gizmo_drag` / `drag` 的逆操作落到 `docs/07-safety-undo.md` 逆操作表的"**设属性**"行（`do = set(new_transform)`、`undo = set(old_transform)`）；若同时涉及换父，按"换父"行组合。**新增写操作必须补进那张表**——注意那张表没有脚本做自动校验（`tools/` 下没有"撤销表检查器"），真正的把关是 `undo/undo_transaction.cpp` 的登记校验 + dry-run 与真执行共用同一串登记代码（见 `docs/07-safety-undo.md` §2）。
3. 检测"这次 drag 到底改没改数据"：比较 `Node3DEditorViewport` 的选择集与选中节点的 `Transform3D` 前后值；改了才 `commit_action()`，没改就 `clear_history` 之外什么都不做（**不要 commit 一个空 action**，空 action 也会占一格 Ctrl+Z）。
4. `is_committing_action()`（`editor/editor_undo_redo_manager.h:128`）为 true 时，**禁止**发起新的 UX 写操作——否则会嵌套 action，撤销语义崩坏。此状态返回 `busy`。

---

## 6. 最小可用集合（MVP）

M3 第一批只做 **6 个**，其余按需增量。选择标准：**覆盖"agent 能看懂界面 + 能把视角和选择摆正 + 能执行一条动作"这条最短闭环**，且每个都能独立验证。

| # | 工具 | 层 | 为什么进 MVP |
|---|---|---|---|
| 1 | `editor_ui.main_screen.switch` | L2 | 一切 UX 操作的前置：3D 的动作在 2D 屏幕上没有意义。入口 `force_focus_dock` 已核实存在且行为确定（`editor/editor_interface.cpp:444-450`），实现成本最低、收益最大 |
| 2 | `editor_ui.viewport.focus_selection` | L1+L2 | 验收"可见性"的最短路径：聚焦后画面必然变化，截图对比一眼可判。且有双入口（命令 `spatial_editor/focus_selection`，`node_3d_editor_plugin.cpp:3665`；状态层 `Node3DEditorViewport::focus_selection()`，`node_3d_editor_viewport.h:570`），可以作为"两层可互为镜像"的样板 |
| 3 | `editor_ui.selection.set` | L2 | 选择是编辑器所有面板的联动枢纽（检查器/场景树/gizmo 都跟着变）。它一改，界面必然有可见变化，是最便宜的"功能性验收探针"。且 `EditorSelection` 的增删接口确定存在（`editor/editor_data.h:305-325`） |
| 4 | `editor_ui.tool_mode.set` | **L1 为主** | 刻意选一个"3D 侧状态层没有 setter"的（`node_3d_editor_plugin.h:457` 只有 getter）。它能强制我们在 MVP 阶段就把命令层打通，否则等做复杂交互时才发现命令层没铺好，成本更高 |
| 5 | `editor_ui.command.run` | L1 | 命令层的主入口。`execute_command` 已核实（`editor/settings/editor_command_palette.cpp:253-266`）。有了它，几百个编辑器动作**当天**就可用，不需要逐个包工具——这是整个 UX 面性价比最高的一条 |
| 6 | `editor_ui.screenshot` | L2 | 前面 5 个的验收手段，也是 LLM 的"眼睛"。没有截图，其余 5 个全都无法验收。实现路径已核实（`editor/editor_node.cpp:4146-4165` 的 15 行） |

**第 0 个（随 P0 一起，不计入 6 个）**：`editor_ui.state.snapshot`。它是纯只读聚合，成本几乎为零，但上面 5 个写操作的 `snapshot_after` 都复用它。**没有它，MVP 的其他工具不合格**（违反 §3 硬规则）。

**明确不进 MVP 的**：`viewport.click_at` / `drag` / `gizmo_drag` / `box_select` 与 `dialog.*`。这些是 T3，误差累积最快、最需要"有图可比对"之后才敢放开。**先让 agent 会切屏幕、会选、会跑命令、会看截图，再教它点鼠标。**

---

## 7. 验收清单：怎么验证 agent 真的会操作界面

人工验收（每一条都要**肉眼看到**，不看返回值）：

1. **切屏幕**：让 agent 从 3D 切到 Script 再切回 3D。**看得见**：顶部主屏幕标签跟着变；切到 Script 时脚本编辑器占据主区域；切回 3D 后分屏布局保持原样（不是被重置成 1 视口）。
2. **面板开关**：让 agent 关掉 Scene 面板再打开。**看得见**：面板消失/出现；Inspector 的宽度不被挤坏；再打开时回到原来的槽位。
3. **工具模式**：让 agent 依次切到移动/旋转/缩放。**看得见**：工具栏按钮的高亮跟着变；选中一个节点后 gizmo 从箭头变圆环再变方块。
4. **吸附**：让 agent 打开吸附并把平移步长设成 0.5，然后拖一个节点。**看得见**：节点位置落在 0.5 的整数倍上；不吸附时同样的拖拽会落在任意小数。
5. **聚焦与缩放**：让 agent 选中一个远处节点并聚焦。**看得见**：画面立刻把它放到视野中央且大小合适；缩放后物体明显变大/变小，且画面中心不跳（锚点在中心）。
6. **选择联动**：让 agent 选中 3 个节点。**看得见**：场景树对应行高亮、检查器切换成多选状态、3D 视口出现 3 个选中框。
7. **命令执行**：让 agent 跑一条命令（例如打开命令面板本身、或切换网格显示）。**看得见**：效果与手动按快捷键**完全一致**；跑一条不存在的命令返回 `not_found` 而不是让编辑器报错。
8. **截图验收**：让 agent 做任意写操作，检查返回里**必有** `snapshot_after` 或截图（`base64` / 大图 `__bin__`）。抽查一次：把 snapshot 里的 `main_screen` / `tool_mode` / `camera` 与肉眼看的一致。
9. **对话框不卡死**：构造一个会弹确认框的动作（例如关掉未保存的场景），让 agent 执行。**必须**：在 `timeout_ms` 内返回并附 `dialog.list` 结果，**不许**调用一直挂着；agent 能自己选择 `dialog.cancel` 退出。
10. **撤销栈不被污染**：手动编辑一个节点（产生一条 undo），然后让 agent 做 3 次切屏幕 + 3 次移相机 + 1 次工具模式切换。之后按 **一次** Ctrl+Z，**必须**把刚才那次手动编辑撤销掉——中间那 7 次 UX 操作**一个都不能出现在撤销栈里**。
11. **拖拽进撤销栈**：让 agent 用 `gizmo_drag` 移动一个节点，按一次 Ctrl+Z，节点回到原位（且子节点一起回来）。
12. **坐标系正确**：让 agent 在 3D 视口里点一个明显的小物体（比如一个立方体）。**看得见**：选中的是那个立方体，不是它旁边的地面；把窗口拉宽 200px 后重复，**仍然**选得中（证明坐标来自实时 snapshot 而非缓存）。

自动化验收（进 CI）：

- `python tools/check-layout.py` 通过（只新增 `docs/` 与 `specs/tools/` 下的文件）。
- `editor_ui.toml` 能被 TOML 解析，工具数 25，tier 分布 T1=8 / T2=11 / T3=6。
- 所有 `undo = true` 的工具都有 `dry_run = true`（对应 `docs/07-safety-undo.md` 的 CI 检查）。
- 所有 `async = true` 的工具都有 `timeout_ms` 参数（§4 的硬性要求）。
- 所有引用到的 capability 都在 `specs/capabilities.toml` 里存在——**当前不满足**：`editor.ui.read` / `editor.ui.write` / `editor.ui.input` / `editor.ui.dialog` 四个位尚未登记，需主线补齐后此检查才有意义。

### 7.1 需要新增的能力位（提交给主线）

| 能力位 | 组 | 理由 |
|---|---|---|
| `editor.ui.read` | `read` | 读界面状态（主屏幕/面板/工具模式/相机/选择/菜单/命令/对话框）。与 `scene.read` 区别：不返回任何工程数据，只返回编辑器自身的呈现状态。若复用 `scene.read`，只读会话会获得"界面侦察"能力却看不出风险边界 |
| `editor.ui.write` | `write` | 改界面状态（切屏幕、开关面板、切工具模式、设吸附、设相机、缩放、跑命令）。`editor` profile 可授予；`ci` 不应授予（CI 里切屏幕毫无意义，却会让截图基线漂移） |
| `editor.ui.input` | `danger` | 往编辑器视口注入输入事件。副作用难预测，与 `input`（注入到游戏）同级的危险度，但作用域不同（编辑器 vs 运行中游戏），故独立一位而非复用 `input` |
| `editor.ui.dialog` | `danger` | 应答模态对话框。一次 `accept` 可能覆盖文件、丢弃未保存修改、改项目设置 — 是全套工具里单次副作用最大的一类 |

复用已有位：`editor.select`（`selection.set` / `selection.add`，`specs/capabilities.toml` 的 `group.write` 已有）、`render.read`（`screenshot`，同文件 `group.read` 已有）。

`docs/06-tool-surface.md` §3.6 已经为 `editor.main_screen` 标注了能力位 `editor.ui` 并注明"specs 尚未定义此位"——上表是对那条占位的具体化（拆成 read/write/input/dialog 四档，因为它们的授权对象差别很大：只读会话要能看，CI 不该能写，输入注入必须单独审批）。

---

## 附：本文引用的 Godot 4.8 源文件清单

| 文件 | 用途 |
|---|---|
| `editor/settings/editor_command_palette.h/.cpp` | L1 命令层的唯一入口 |
| `editor/settings/editor_settings.h` | `ED_SHORTCUT` 系列（已非宏） |
| `editor/editor_interface.h/.cpp` | L2 主入口：视口、主屏幕、撤销、选择、吸附 |
| `editor/editor_node.h/.cpp` | 主屏幕实例、gui_base、截图参考实现 |
| `editor/editor_main_screen.h` | 主屏幕（DockTabContainer）与 next/prev |
| `editor/docks/editor_dock.h` | 单面板开关 |
| `editor/docks/editor_dock_manager.h` | 面板集合、聚焦、显隐 |
| `editor/editor_data.h` | `EditorSelection` |
| `editor/editor_undo_redo_manager.h` | UndoRedo action 构造 |
| `editor/scene/3d/node_3d_editor_plugin.h/.cpp` | 3D 工具模式、吸附、快捷键路径 |
| `editor/scene/3d/node_3d_editor_viewport.h/.cpp` | 视口相机 `get_state/set_state`、focus、射线 |
| `editor/scene/canvas_item_editor_plugin.h` | 2D 工具模式 setter、2D 缩放/偏移 |
| `scene/debugger/canvas_item_manipulator.h` | 2D 工具枚举 |
| `core/input/input.h` | `parse_input_event` |
| `scene/main/viewport.h` | `push_input`、`get_texture`、`get_camera_3d` |
| `scene/main/window.h` | exclusive 窗口语义 |
| `scene/gui/dialogs.h/.cpp` | AcceptDialog / ConfirmationDialog 与 confirmed 信号 |
| `scene/3d/camera_3d.h` | 投影/反投影 |
| `editor/gui/editor_toaster.h` | 非阻塞提示（不是对话框） |
| `modules/websocket/websocket_peer.h`、`wsl_peer.h` | 仅用于说明"通道不是难点" |
