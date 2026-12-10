# G50 3D 视口点击选择

目标：在 G49 的 `editor.view click` 上补 3D 主屏，按归一化坐标注入左键 press/release，选中被射线命中的 `Node3D`；仍不新增工具。

## 入口与参数

复用 `editor.view` 的 `click` action：

| 参数 | 类型 | 默认 | 说明 |
|---|---|---|---|
| `action` | string | `state` | `click` |
| `space` | string | `2d` | `2d` 或 `3d` |
| `x` | float | 0.5 | 视口横向归一化坐标 0..1 |
| `y` | float | 0.5 | 视口纵向归一化坐标 0..1 |
| `viewport_index` | int | 0 | 0..3，仅 3D 使用 |

`space` 既不是 `2d` 也不是 `3d` 时返回 `unsupported`；`x/y` 越界返回 `invalid_params`。

3D 返回字段：

| 字段 | 说明 |
|---|---|
| `clicked` | 固定 `true` |
| `space` | `3d` |
| `viewport_index` | 使用的 3D 视口 |
| `point` | 注入事件的视口局部像素坐标 |
| `normalized` | 调用方传入的 `x/y` |
| `selected` | 点击后的完整逻辑路径列表 |
| `selection_count` | `selected` 的数量 |

3D 不返回 `world_point`：命中点由编辑器内部射线求交，不在工具层重复推算。

## 实现

- `engine/modules/agent/editor/editor_view_tools.cpp`
  - `click` 分支先按 `space` 分派；3D 取 `Node3DEditor::get_editor_viewport(viewport_index)` 的 `get_surface()`，用控件尺寸把归一化坐标换成局部 `Point2`。
  - 构造左键 `InputEventMouseButton` press/release，`surface->emit_signal("gui_input", event)` 注入。该信号连接到 `Node3DEditorViewport::_sinput`，press 走 `_select_ray` 记录命中对象，release 走 `_select_clicked` 更新 `EditorSelection`。
  - `Main::iteration()` 后读 `EditorInterface::get_selection()->get_full_selected_node_list()`，用 `_selected_node_paths` 过滤到 edited scene 并输出完整逻辑路径。
  - `dry_run` 返回 `would_click`、`point`、`normalized`、`viewport_index`，不注入事件、不改选择。
- `specs/tools/editor.toml` 的 `editor.view` 已包含 `x/y` 与 `viewport_index`；本次只扩行为，不改工具数。
- 工具面仍 **59 个产品工具 / 12 个能力位**。

## 验收

- 夹具：`tests/fixtures/g50-project`，`Node3D Main` 下 `MeshInstance3D Box`（默认 `BoxMesh`）。
- `tests/g50_editor_click_3d.py`：默认 headless **11 项 0 失败**；`--headful` 同为 **11 项 0 失败**。
  - 覆盖：工具数、`scene.open`、切 3D、选中 Box、`focus`、3D dry-run、`space=3d` 回包、点击中心选中 Box、`selection_count`、越界参数拒绝。
- 回归：`tests/g49_editor_click.py` headless 15/0、`--headful` 15/0（把原“3D 不支持”断言改为“未知 space 拒绝”）；`tests/g38_editor_view.py` 28/0。
- 编译：`%TEMP%\g50-build-1.log` exit=0；日志 `%TEMP%\g50-test-headless-1.out`、`%TEMP%\g50-test-headful-1.out`。

## 边界

- 点击是编辑器 UI 事件，不进入 `UndoRedo`，不修改场景/资源/`scene_version`。
- 命中依赖编辑器 gizmo BVH 与 `Node3DEditorViewport::_select_ray`；没有可见网格/gizmo、被锁定或不在 edited scene 内的节点不会被选中。
- 3D 视口已有选中节点且工具模式为 move/rotate/scale 时，press 可能进入变换拖拽；当前只注入同点 press/release，不产生位移。真正的 gizmo 拖拽仍未实现。
- 仍不支持拖拽、多选追加（Shift）和 2D/3D 以外的视口；2D/3D 框选由 G51 的 `select_box` 补上。
