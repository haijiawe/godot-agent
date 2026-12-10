# G55 — 3D 视口沿轴位移

> 状态：完成。`editor.view` 新增 `translate` 动作，不新增产品工具，工具面仍 59 个。
> 验收：headless 17/0，真窗口 17/0；G49–G54、G38、G53、G1、G2 回归全绿。
> G84 追加 `drag deterministic=true` 的 gizmo 命中与 `drag_distance` 推导，G55 扩到 22/0。

## 1. 入口与参数

| 参数 | 类型 | 默认 | 说明 |
|---|---|---|---|
| `action` | string | `state` | 取 `translate` |
| `axis` | string | `x` | `x` / `y` / `z`，世界轴（gizmo 当前基） |
| `translate_distance` | float | `1.0` | 世界单位，非零且绝对值 ≤ 1000 |
| `viewport_index` | int | `0` | 0..3 |

`distance` 仍属于 `camera` 动作；3D 位移刻意用 `translate_distance`，避免同一个参数在不同 action 下换语义。

返回：

- `before` / `after` / `delta`：选中节点全局变换的 origin（`[x,y,z]`）。
- `start` / `end` / `normalized_start` / `normalized_end`：gizmo 手柄抓取点与目标点的屏幕坐标。
- `translated`：`after` 与 `before` 的距离是否大于 0.0001。
- `tool_mode_before` / `tool_mode_after`：动作会临时切到 `move`，结束后恢复原工具模式。
- dry-run 返回 `would_translate` / `would_switch_tool_mode`，不改节点、不改场景版本、不切工具模式。

## 2. 实现路径

1. 要求编辑器主屏幕为 3D，且 `get_single_selected_node()` 恰好一个 `Node3D`。
2. 检查 `transform_gizmo` 可见；`Node3DEditor::update_transform_gizmo()` 后读 `get_gizmo_transform()`。
3. 按 Godot `node_3d_editor_viewport.cpp` 的 `gizmo_scale` 公式复算世界尺度：
   `gizmo_size / dd * MAX(1,EDSCALE) * MIN(400*MAX(1,EDSCALE), height) / (400*MAX(1,EDSCALE))`；
   `dd` 由相机 `unproject_position` 在 gizmo 深度处沿相机 up 取两点差得到。
4. 手柄中心 = `gt.origin + axis * gizmo_scale * (GIZMO_ARROW_OFFSET + GIZMO_ARROW_SIZE/2)`；
   目标点 = 手柄中心 + `axis * translate_distance`；两点用 `Camera3D::unproject_position()` 投影到屏幕。
5. 切到 `move` 工具模式，向 `Node3DEditorViewport::get_surface()` 注入左键 press、4 步 motion、release。
6. `Main::iteration()` 后回读节点；标准 gizmo 的 `commit_transform()` 已写入
   `EditorUndoRedoManager`，action 名为 `Translate`（无 `[agent] ` 前缀）。
7. 撤销必须用 `editor.undo(agent_only=false)`，与 G52 的 2D 拖拽一致。

## 3. 边界

- 单轴鼠标注入路径只做单节点、单轴、定长位移；多选与平面由 G58/G59 走直接变换（见 [62](62-g58-editor-plane-transform.md)、[63](63-g59-editor-multi-transform.md)）。
- 手柄抓取点必须落在 3D surface 内；目标点允许超出视口（拖拽 gizmo 时鼠标越界是正常操作）。
- 若 gizmo 隐藏、没有单选 `Node3D`、3D 视口不可用，返回 `precondition_failed`。
- `axis` 不是 `x/y/z`、`translate_distance` 为零或超过 1000，返回 `invalid_params`。
- 位移本身是编辑器 UI 手势 + 编辑器撤销栈，不改 `scene_version` 以外的协议；`scene_version` 由场景变更信号推进。
- 恢复工具模式时使用原模式名；默认 3D 工具模式是 `transform`，不是 `select`。

## 4. 证据

```powershell
& D:\Dev\Python315\python.exe tests\g55_editor_translate_3d.py
& D:\Dev\Python315\python.exe tests\g55_editor_translate_3d.py --headful
```

本机结果：headless `17 passed / 0 failed`（`%TEMP%\g55-test-headless-7.out`），
真窗口 `17 passed / 0 failed`（`%TEMP%\g55-test-headful-4.out`）。

回归：

```text
G49 15/0  G50 11/0  G51 16/0  G52 13/0  G54 12/0  G38 28/0  G53 27/0
G1 L2 32 checks  G2 103 checks
```

## 5. 关键文件

- `engine/modules/agent/editor/editor_view_tools.cpp`
- `specs/tools/editor.toml`
- `engine/modules/agent/register_tools.cpp`（生成）
- `tests/g55_editor_translate_3d.py`
