# G60：editor.view 追加选择（click / select_box）

> 状态：完成。`editor.view` 的 `click` 与 `select_box` 新增 `additive: bool`，用于在现有选择上追加，而不是替换。headless 36/0、真窗口 36/0。

## 1. 问题

G49–G51 的 `click` / `select_box` 每次都会替换选择：

- `click` 注入普通左键 press/release，视口按默认语义清空并选中命中的节点。
- `select_box` 在注入前显式 `EditorSelection::clear()`，框选结果只包含矩形内节点。

需要在同一高层工具内支持“保留原选择并追加”，避免为追加选择再开一个低层工具。

## 2. 实现

### 2.1 click

`click` 不使用带 Shift 的鼠标事件，而是自己完成并集：

1. `additive=true` 时，点击前记录 `EditorSelection::get_top_selected_node_list()` 的 `ObjectID`。
2. 注入普通左键 press/release，让视口完成一次正常命中与选择。
3. 点击后按 `ObjectDB::get_instance(id)` 找回仍然存活的节点，未选中的用 `EditorSelection::add_node()` 补回。
4. 返回 `retained_count` 与最终 `selected/selection_count`。

这样做是因为 2D 的 `CanvasItemManipulator` 在 Shift 按下时会进入框选分支：零尺寸框选在 release 时找不到任何完整落在矩形内的节点，结果既不追加也不选中。直接做并集在 2D/3D 行为一致，也不依赖视口的 Shift 手势。

### 2.2 select_box

`additive=true` 时：

- 跳过 `selection->clear()`；
- 给注入的 press/motion/release 都设置 `shift_pressed=true`，由 2D/3D 视口自身完成追加框选。

`additive=false` 保持原有先清空再框选的行为。

### 2.3 参数与返回

- `specs/tools/editor.toml` 的 `editor.view` 增加 `additive: bool = false`，生成物同步。
- `click` 返回新增 `additive`、`retained_count`；`select_box` 返回新增 `additive`。
- dry-run 只回报计划，不改变选择。

## 3. 验证

测试 `tests/g60_editor_additive_select.py`，夹具 `tests/fixtures/g60-project`：

- 2D click：普通点击只选背景；预选远处 `Anchor` 后追加点击保留 `Anchor` 并加入背景；dry-run 不改选择。
- 2D select_box：全视口框选保留 `Anchor`，同时选中 `BoxA/BoxB`；普通框选丢弃 `Anchor`。
- 3D click：预选远处 `Anchor`，追加点击保留 `Anchor` 并加入 `Backdrop`；普通点击只选 `Backdrop`。
- 3D select_box：全视口框选保留 `Anchor` 并加入框内节点；普通框选丢弃 `Anchor`。

结果：

- headless 36/0（`%TEMP%\g60-test-headless-7.out`）
- 真窗口 36/0（`%TEMP%\g60-test-headful-2.out`）
- 同构建回归：G38 28/0、G49 15/0、G51 16/0、G55 17/0、G56 20/0、G57 22/0、G58 24/0、G59 26/0（`%TEMP%\g60-reg-*.out`）

## 4. 边界

- `additive` 只实现“追加”，不实现“再次点击取消选择/切换”。
- `click` 的追加按顶层选择记录；父子同选时只保留顶层父节点。
- `select_box` 的追加依赖视口 Shift 框选语义，框选仍只选中完整落在矩形内的节点。
- 3D gizmo 鼠标拖拽手势仍未覆盖；G60 不改变 G55–G59 的变换路径。
