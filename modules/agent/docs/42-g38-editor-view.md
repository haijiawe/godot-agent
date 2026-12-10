# G38 `editor.view`

> 状态：已完成。真机 `tests/g38_editor_view.py` 28 项 0 失败（`%TEMP%\g38-test-1.out`，构建 `%TEMP%\g38-build2.log`）。
> 后续 G48–G61 在同一工具追加 `screenshot/click/select_box/drag/zoom/translate/scale/rotate`、`additive` 追加选择与选择锁/组，见 [52](52-g48-editor-screenshot.md)–[65](65-g61-selection-lock-group.md)；本页只描述 G38 原始动作。

## 1. 工具

`editor.view`：`editor.control` / T2 / `editor_only=true` / `dry_run=true`。

| `action` | 作用 |
|---|---|
| `state` | 读主屏幕、当前 2D/3D 工具、3D snap、相机与 2D zoom |
| `main_screen` | 按 `name` 切换主屏幕（2D/3D/Script/AssetLib 等） |
| `tool_mode` | 2D 走 `CanvasItemEditor::set_current_tool`；3D 通过 `EditorSettings` 快捷键找到持有同一 `Shortcut` 的按钮并触发 `pressed`；3D `list_select` 没有快捷键，G63 改为按 `ListSelect` 图标找按钮，文本判据回退 |
| `snap` | 3D 平移/旋转/缩放吸附开关与步长 |
| `camera` | 3D 视口相机位置、旋转、距离、正交；写后 `get_controller()->update_camera(0)` |
| `focus` | 聚焦当前选择 |

`viewport_index` 0..3 选择 3D 视口；`position` 为 `[x,y,z]`；`translate`/`rotate`/`scale`
是吸附步长；`enabled` 控制吸附；`orthogonal` 控制正交投影。

G55–G59 的 3D 变换：`translate` / `scale` / `rotate` 的 `axis` 支持单轴 `x/y/z` 和平面 `xy/xz/yz`；单选单轴位移/缩放仍通过视口手柄注入，平面与多选走直接变换，多选旋转绕 gizmo pivot。

G60 的追加选择：`click` / `select_box` 接受 `additive`。click 先记录顶层选择，普通点击后把仍存活的原节点补回；select_box 跳过 `clear()` 并给注入事件带 Shift，由视口自身追加。dry-run 不改选择。

G61 的选择命令：`lock` / `unlock` / `group` / `ungroup` 按当前 2D/3D 编辑器 dock 内的快捷键按钮触发 Godot 原生选择命令；`state.selection` 返回每个顶层选中节点的 `path/type/locked/grouped`。2D `tool_mode` 补上 `edit_pivot` 与 `list_select`。G63 的 3D `tool_mode list_select` 按 `ListSelect` 图标触发原生工具栏按钮，`accessibility name` / tooltip 仅作回退（见 `docs/67`）。

## 2. 边界

- G38 当时 2D 视口 zoom 没有公开 setter（`_update_zoom` 为 private），只能读 `zoom_2d`；G54 已改为向 2D surface 注入滚轮，见 [58](58-g54-editor-zoom.md)。
- 3D 工具模式覆盖 select/move/rotate/scale/transform/ruler/list_select；`list_select` 没有快捷键或公开 setter，G63 按工具栏图标按钮触发；2D 的 `edit_pivot/list_select` 由 G61 补上。
- 选择锁/组是编辑器元数据，不写 `UndoRedo` 的 `[agent]` 前缀；撤销要 `editor.undo(agent_only=false)`。3D 只处理 `Node3D`，2D 只处理 `CanvasItem`。
- 相机动作只改编辑器视口，不动场景节点，不写 `UndoRedo`。
- headless 没有真实渲染输出；截图/像素级验证不在本工具范围。
