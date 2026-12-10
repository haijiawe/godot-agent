# G52 编辑视口 2D 拖拽

目标：在 G49–G51 的点选与框选之后补“选中后拖动”的能力，仍不新增工具——扩展 `editor.view` 的 `action="drag"`，保持“少量高层工具”。

## 1. 契约

`editor.view` 新增：

| 参数 | 类型 | 默认 | 说明 |
|---|---|---|---|
| `action` | string | `state` | 新增 `drag` |
| `space` | string | `2d` | 当前只接受 `2d`；`3d` 返回 `unsupported` |
| `x` / `y` | float | 0.5 / 0.5 | 拖拽起点，归一化 0..1 |
| `x2` / `y2` | float | 0.75 / 0.75 | 拖拽终点，归一化 0..1；必须与起点不同 |

返回：`dragged`、`space`、`from`/`to`（控件局部像素）、`normalized`、`world_from`/`world_to`（场景世界坐标）、`selected`、`selection_count`。`dry_run` 返回 `would_drag` 与同样的坐标字段，不注入事件。

## 2. 实现

- `engine/modules/agent/editor/editor_view_tools.cpp`
  - `drag` 分支复用 G51 的 `_viewport_surface` / `_emit_mouse_button` / `_emit_mouse_motion` / `_normalized`。
  - 在 2D 视口表面注入左键 press → 4 步 `InputEventMouseMotion` → 同终点 release；首步越过 `CanvasItemManipulator` 的 `DRAG_QUEUED` 阈值（`8 * MAX(1, scale) / zoom`）后进入 `DRAG_MOVE`，后续 motion 调 `_edit_set_position`，release 走 `commit_drag()`。
  - 拖动本身由编辑器 `CanvasItemEditor::_commit_canvas_state_requested` 生成 `UndoRedo` action；工具只负责注入手势与回读选择，不直接 `set()` 节点属性。
  - `Main::iteration()` 后回读 `EditorInterface::get_selection()`，输出完整逻辑路径。
- `specs/tools/editor.toml`：`editor.view` 的 summary 增加 `2D drags`；`x2/y2` 复用 G51 已登记的 float 参数，不新增工具。
- 工具面仍 **59 个产品工具 / 12 个能力位**。

## 3. 测试

`tests/g52_editor_drag.py` 复用 `tests/fixtures/g49-project`：

- 打开 `g49_scene.tscn`、切 2D、选中并 `focus` Polygon，等待画布几何稳定。
- 用 `state.canvas_origin / viewport_size` 反算世界原点，点击选中 `/root/Main/Polygon`。
- dry-run 断言 `would_drag=true`，位置与 `scene_version` 都不变。
- 实际拖拽 120 px，断言 `dragged=true`、Polygon 仍被选中、位置水平 +120（±4）、`scene_version` 增加。
- `editor.undo(agent_only=false)` 断言位置回到拖动前；编辑器自己创建的 action 不带 `[agent] ` 前缀，因此这里不能用默认 `agent_only=true`。
- `space=3d` 返回 `unsupported`，`expected=2d`。

结果：headless 13/0、`--headful` 13/0。日志 `%TEMP%\g52-test-headless-3.out`、`%TEMP%\g52-test-headful-1.out`；构建 `%TEMP%\g52-build-1.log`。

## 4. 边界

- 只支持 2D 视口拖拽；3D 的 gizmo/轴拖拽仍未实现。
- 不做 Shift 追加选择（G60 的 `click/select_box additive` 覆盖点击与框选，不含 drag）；按下时命中节点会按编辑器默认行为替换选择。
- 拖拽是真实编辑器手势，会产生编辑器撤销 action；它不经过 `scene.mutate`，因此 `base_version` 不参与这次手势，撤销/重做由 `editor.undo` 驱动。
- `dry_run` 只计算坐标，不注入事件、不改选择、不写撤销栈。
