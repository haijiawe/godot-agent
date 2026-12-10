# G61 `editor.view` 选择锁/组与 2D 工具模式

> 状态：已完成。headless `43/0`（`%TEMP%\g61-test-headless-2.out`），真窗口 `43/0`（`%TEMP%\g61-test-headful-2.out`），构建 `%TEMP%\g61-build-2.log` EXIT=0。
> 不新增工具，仍为 59 个产品工具 / 12 个能力位。

## 1. 新增动作

`editor.view` 增加四个改选择状态的 action：

| `action` | 作用 |
|---|---|
| `lock` | 锁定当前顶层选择；3D 只处理 `Node3D`，2D 只处理 `CanvasItem` |
| `unlock` | 解锁当前顶层选择 |
| `group` | 把当前顶层选择标记为编辑器组 |
| `ungroup` | 取消编辑器组标记 |

`state` 额外返回 `selection` 数组，每项为 `{path, type, locked, grouped}`，用于直接观察当前选择状态。

`tool_mode` 的 2D 分支补上 `edit_pivot` 与 `list_select`，与 `CanvasItemManipulator` 已有模式对齐；3D 分支仍为 `select/move/rotate/scale/transform/ruler`。

## 2. 实现

- `_button_for_shortcut_in(root, path)` 只在目标编辑器 dock（`Node3DEditor` 或 `CanvasItemEditor`）内按 `EditorSettings` 的 `Shortcut` 找按钮。锁/组按钮在 2D 与 3D 共用 `editor/lock_selected_nodes` 等快捷键，不能再用全局第一命中，否则会按到另一个编辑器的按钮。
- 找到按钮后 `emit_signal("pressed")`，由 Godot 自己的 `_menu_item_pressed` 走 `UndoRedo`：`Lock Selected` / `Unlock Selected` / `Group Selected` / `Ungroup Selected`。因此撤销必须 `editor.undo(agent_only=false)`。
- 动作先读 `_selection_meta_states()`；空选择返回 `precondition_failed` + `reason=no_selection`。
- 已经是目标状态时直接返回 `already=true / applied=false / changed=false`，不生成空 `UndoRedo`。
- `dry_run` 返回 `would_apply`，不按按钮、不改元数据。
- 返回 `space/count/selected_before`；真实执行后再给 `selected_after/changed/applied`。

## 3. 测试覆盖

`tests/g61_editor_lock_group.py`，夹具 `tests/fixtures/g61-project/`：

- 3D：双选 `A/B` 锁、重复锁幂等、撤销解锁、锁后解锁、组、重复组幂等、取消组、撤销取消组。
- 2D：双选 `A/B` 锁/解锁/组/取消组；2D `edit_pivot`、`list_select`、`select` 模式切换与回读。
- `state.selection` 的 `path/type/locked/grouped` 回读。
- `dry_run` 不锁；空选择拒绝。
- 同构建回归：G38 28、G49 15、G51 16、G55 17、G56 20、G57 22、G58 24、G59 26、G60 36，全部 0 失败。

## 4. 边界

- 3D `list_select` 在 G61 时未暴露：该模式没有快捷键，也没有公开 setter；G63 已改为按 `ListSelect` 图标触发原生工具栏按钮，见 `docs/67`。后续列表项选择没有可注入的稳定入口，仍不做。
- 锁/组是编辑器元数据（`_edit_lock_` / `_edit_group_`），不是场景节点属性；混合选择里非 `Node3D`/`CanvasItem` 的节点会被 Godot 原生处理器忽略。
- 组标记不改变节点父子关系；它只影响编辑器点击时是否选中父节点。
- 该动作不写 `scene_version`，撤销走编辑器撤销栈。
