# G49 2D 视口点击选择

目标：补上 v1 在编辑器中“用坐标点选节点”的能力，不新增工具——扩展 `editor.view` 的 `action="click"`，保持“少量高层工具”。

## 入口与参数

`editor.view` 新增：

| 参数 | 类型 | 默认 | 说明 |
|---|---|---|---|
| `action` | string | `state` | 新增值 `click` |
| `space` | string | `2d` | `2d` 或 `3d`；G49 引入 2D，3D 由 G50 扩展 |
| `x` | float | 0.5 | 视口横向归一化坐标 0..1 |
| `y` | float | 0.5 | 视口纵向归一化坐标 0..1 |

`x/y` 在运行时校验；越界返回 `invalid_params`。

`dry_run=true` 返回 `would_click`、`point`、`world_point`、`normalized`，不注入事件、不改选择。

实际执行返回：

| 字段 | 说明 |
|---|---|
| `clicked` | 固定 `true` |
| `space` | `2d` |
| `point` | 注入事件的视口局部像素坐标 |
| `world_point` | 该像素按当前 `global_canvas_transform` 反算的世界坐标 |
| `normalized` | 调用方传入的 `x/y` |
| `selected` | 点击后的完整逻辑路径列表 |
| `selection_count` | `selected` 的数量 |

## 实现

- `engine/modules/agent/editor/editor_view_tools.cpp`
  - `_point2_json`：Point2 → `[x,y]`，供 `point/world_point/view_offset/canvas_origin/viewport_size` 复用。
  - `tool_editor_view` 的 `click` 分支：
    1. 只接受 `space="2d"`；`x/y` 必须在 0..1。
    2. `CanvasItemEditor::get_singleton()->get_viewport_control()` 取 `CanvasItemEditorViewport`，尺寸为 0 时返回 `precondition_failed/viewport_has_no_size`。
    3. 归一化坐标乘视口尺寸得到局部 `Point2`，并记录按 `EditorNode::get_scene_root()->get_global_canvas_transform()` 反算的 `world_point`。
    4. 构造左键 `InputEventMouseButton` press/release（`position/global_position` 都用同一个局部点），`surface->emit_signal("gui_input", event)` 注入。该信号已连接到 `CanvasItemEditor::_gui_input_viewport`，内部转给 `CanvasItemManipulator::_gui_input_select`。
    5. `Main::iteration()` 处理一帧，再读 `EditorInterface::get_selection()->get_full_selected_node_list()`，用 `_selected_node_paths` 输出 `/root/Main/Polygon` 形式的完整逻辑路径。
- `editor.view state` 增加 `view_offset`、`viewport_size`、`canvas_origin`（均为 `[x,y]`），让调用方能把世界坐标和归一化坐标对齐；这些字段是只读视图状态，不改变场景。
- `specs/tools/editor.toml`：`editor.view` 增加 `x/y` float；生成器不接受 float 的 `min/max`，范围校验放在运行时。
- 工具面仍 **59 个产品工具 / 12 个能力位**。

## 验收

- 夹具：`tests/fixtures/g49-project`，`Node2D Main` 下 `Polygon2D Polygon`，顶点 `(-100,-100,100,-100,100,100,-100,100)`。
- `tests/g49_editor_click.py`：默认 headless **15 项 0 失败**；`--headful` 同为 **15 项 0 失败**。
  - 覆盖：工具数、`scene.open`、切 2D、选中 Polygon、`focus`、`state` 画布几何、dry-run 不点击、按画布原点反算归一化坐标、点击选中 Polygon、`world_point` 落回世界原点、空画布点击清空选择、越界参数拒绝、未知 `space` 明确 `unsupported`。
- 诊断结论：首轮点击中心选不中不是输入链路问题，而是 `focus_selection()` 后窗口继续布局，视口从 602px 高长到 842px，画布没有重新居中，`y=0.5` 落在 Polygon 下方 120px；用 `state.canvas_origin / state.viewport_size` 反算目标点后点击正常。该结论已固化进用例，避免再次把“窗口尺寸变化”误判成点击失效。
- 编译：`%TEMP%\g49-build-8.log` exit=0；中途 `g49-build-1.log` 缺少 `editor/editor_selection.h`、`g49-build-4.log` 的 `Node::get_signal_connection_list` 单参数重载、`g49-build-6.log` 的 `Transform2D::origin` 均已修正。
- 日志：`%TEMP%\g49-test-headless-3.out`、`%TEMP%\g49-test-headful-9.out`。

## 边界

- G49 引入 2D 普通左键点击；3D 点击由 G50 扩展，2D/3D 框选由 G51 扩展；拖拽与 gizmo 拖拽尚未实现。
- 点击是编辑器 UI 事件，不进入 `UndoRedo`，不修改场景/资源/`scene_version`；选择状态属于编辑器会话。
- `x/y` 是视口局部像素的归一化值，不是世界坐标；需要精确世界坐标时先读 `state.canvas_origin` 与 `zoom_2d` 反算。
- 点击可能命中编辑器辅助元素（网格、手柄）或空白；是否命中节点由 `CanvasItemManipulator` 的命中测试和节点 `_edit_is_selected_on_click` 决定。
- 注入事件只发到 2D 视口控件，不经过全局输入路由；不会触发其他编辑器快捷键或全局 UI。
