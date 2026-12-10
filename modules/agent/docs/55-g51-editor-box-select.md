# G51 编辑视口框选

目标：在 G49/G50 的 `editor.view click` 之后补 `select_box`，用两个归一化角点向 2D/3D 视口注入 press→motion→release，让编辑器按矩形区域选中节点；仍不新增工具。

## 入口与参数

复用 `editor.view`，新增 action：

| 参数 | 类型 | 默认 | 说明 |
|---|---|---|---|
| `action` | string | `state` | `select_box` |
| `space` | string | `2d` | `2d` 或 `3d` |
| `x` / `y` | float | 0.25 / 0.25 | 起点归一化坐标 0..1 |
| `x2` / `y2` | float | 0.75 / 0.75 | 终点归一化坐标 0..1，必须 `x2 > x` 且 `y2 > y` |
| `viewport_index` | int | 0 | 0..3，仅 3D 使用 |

`space` 非法返回 `unsupported`；任一坐标越界、或终点不在起点右下方，返回 `invalid_params`。

返回字段：

| 字段 | 说明 |
|---|---|
| `box_selected` | 固定 `true` |
| `space` | `2d` 或 `3d` |
| `viewport_index` | 仅 3D 返回 |
| `from` / `to` | 注入事件的视口局部像素坐标 |
| `normalized` | `[x, y, x2, y2]` |
| `world_from` / `world_to` | 仅 2D 返回：换算到世界坐标的框角 |
| `selected` | 框选后的完整逻辑路径列表 |
| `selection_count` | `selected` 的数量 |

`dry_run` 返回 `would_select`、`from/to`、`normalized` 和 2D 世界角点，不注入事件、不改选择。

## 实现

- `engine/modules/agent/editor/editor_view_tools.cpp`
  - 新增 `select_box` 分支，复用 `_viewport_surface`、`_emit_mouse_button`、`_emit_mouse_motion` 与 `_normalized`。
  - 2D 取 `CanvasItemEditor::get_viewport_control()`；3D 取 `Node3DEditor::get_editor_viewport(viewport_index)->get_surface()`。按控件尺寸把四个归一化值换成两个局部 `Point2`。
  - 先 `EditorSelection::clear()`，再注入左键 press，分四步注入 `InputEventMouseMotion`，最后同点 release，保证超过编辑器的拖拽阈值。
  - 2D 的 press 在空白处进入 `DRAG_BOX_SELECTION`，release 触发 `find_canvas_items_in_rect` 并发出 `box_selected`；3D 的 press 在空白处设置 `view_3d_controller->cursor.region_select`，motion 更新 `region_end`，release 走 `_select_region()`。
  - `Main::iteration()` 后读 `EditorSelection::get_full_selected_node_list()`，用 `_selected_node_paths` 过滤并输出完整逻辑路径。
- `specs/tools/editor.toml` 的 `editor.view` 增加 `x2/y2` 两个 float 参数；参数表不能给 float 写 `min/max`，范围在运行时校验。
- 工具面仍 **59 个产品工具 / 12 个能力位**。

## 验收

- 夹具：复用 `tests/fixtures/g49-project` 的 `Polygon2D Polygon` 与 `tests/fixtures/g50-project` 的 `MeshInstance3D Box`。
- `tests/g51_editor_box_select.py`：默认 headless **16 项 0 失败**；`--headful` 同为 **16 项 0 失败**。
  - 覆盖：工具数、2D/3D 场景打开与主屏切换、两种空间的 dry-run、2D 世界角点、2D 全视口框选 Polygon、3D 0.1..0.9 框选 Box、`selection_count`、反向框拒绝、未知 `space` 拒绝。
- 回归：`tests/g49_editor_click.py` headless/`--headful` 各 15/0；`tests/g50_editor_click_3d.py` 各 11/0；`tests/g38_editor_view.py` 28/0。
- 编译：`%TEMP%\g51-build-1.log` exit=0；日志 `%TEMP%\g51-test-headless-3.out`、`%TEMP%\g51-test-headful-3.out`。

## 边界

- 框选是编辑器 UI 事件，不进入 `UndoRedo`，不修改场景/资源/`scene_version`。
- 2D 只选中**完整落在矩形内**的 CanvasItem；部分相交不选。全视口框选会先选中场景根，测试用完整视口覆盖 `Polygon2D` 验证多边形也被纳入。
- 3D 用编辑器 `_select_region` 的视锥与 gizmo BVH；没有可见网格/gizmo、被锁定或不在 edited scene 内的节点不会被选中。
- 不支持从右下拉到左上、框内局部 gizmo 子元素选择、3D gizmo 拖拽；Shift 追加由 G60 的 `additive` 补上；2D 视口拖拽由 G52 的 `editor.view drag` 补上。
- 选择替换是刻意的：框选前清空旧选择，避免旧 gizmo 干扰 3D 区域选择。
