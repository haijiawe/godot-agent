# G56 — 3D 视口沿轴缩放

> 状态：完成。`editor.view` 新增 `scale` 动作，不新增产品工具，工具面仍 59 个。
> 验收：headless 20/0，真窗口 20/0；G55、G54、G38、G49 同构建回归全绿。

## 1. 入口与参数

| 参数 | 类型 | 默认 | 说明 |
|---|---|---|---|
| `action` | string | `state` | 取 `scale` |
| `axis` | string | `x` | `x` / `y` / `z`，gizmo 当前基的轴 |
| `scale_factor` | float | `1.25` | 目标倍率，`> 0`、`<= 100`、不能等于 `1` |
| `viewport_index` | int | `0` | 0..3 |

`translate_distance` 仍属于 `translate`；缩放使用独立 `scale_factor`，不把“米”和“倍率”混在同一个参数上。

返回：

- `scale_before` / `scale_after` / `delta`：节点局部 `scale`（`[x,y,z]`）。
- `start` / `end` / `normalized_start` / `normalized_end`：缩放手柄抓取点与目标点的屏幕坐标。
- `scaled`：缩放前后距离是否大于 0.0001。
- `tool_mode_before` / `tool_mode_after`：动作会临时切到 `scale`，结束后按实际模式回读。
- dry-run 返回 `would_scale` / `would_switch_tool_mode`，不改节点、不改场景版本、不切工具模式。

## 2. 实现路径

1. 要求编辑器主屏幕为 3D，且 `get_single_selected_node()` 恰好一个 `Node3D`。
2. 检查 `transform_gizmo` 可见；`Node3DEditor::update_transform_gizmo()` 后读 `get_gizmo_transform()`。
3. 按 G55 同一公式复算 `gizmo_scale`，缩放箭头中心：
   `gt.origin + axis * gizmo_scale * (GIZMO_SCALE_OFFSET + GIZMO_SCALE_SIZE/2)`。
4. 目标点沿轴增加 `radius_world * (scale_factor - 1)`。Godot 的缩放拖拽把轴位移除以
   `click.distance_to(center)`，抓取点距离正好等于 `radius_world`，因此位移换算为目标倍率。
5. 切到 `scale` 工具模式，向 `Node3DEditorViewport::get_surface()` 注入左键 press、4 步 motion、release。
6. `Main::iteration()` 后回读 `selected->get_scale()`；标准 gizmo 的 `commit_transform()` 写入
   `EditorUndoRedoManager`，action 名为 `Scale`。
7. 撤销必须用 `editor.undo(agent_only=false)`，与 G52/G55 一致。

## 3. 边界

- 单轴鼠标注入路径只做单节点、单轴、正倍率缩放；不做负倍率/镜像，多选与平面由 G58/G59 走直接变换（见 [62](62-g58-editor-plane-transform.md)、[63](63-g59-editor-multi-transform.md)）。
- 手柄抓取点必须落在 3D surface 内；目标点允许超出视口。
- 若 gizmo 隐藏、没有单选 `Node3D`、3D 视口不可用，返回 `precondition_failed`。
- `axis` 不是 `x/y/z`、`scale_factor <= 0`、`> 100` 或等于 `1`，返回 `invalid_params`。
- 缩放是编辑器 UI 手势 + 编辑器撤销栈；`scene_version` 由场景变更信号推进。
- 使用全局坐标或带旋转的父级时，局部 `scale` 的轴分量不一定等于请求倍率；返回以实际 `scale` 为准。

## 4. 证据

```powershell
& D:\Dev\Python315\python.exe tests\g56_editor_scale_3d.py
& D:\Dev\Python315\python.exe tests\g56_editor_scale_3d.py --headful
```

本机结果：headless `20 passed / 0 failed`（`%TEMP%\g56-test-headless-2.out`），
真窗口 `20 passed / 0 failed`（`%TEMP%\g56-test-headful-2.out`）。

回归：

```text
G55 17/0  G54 12/0  G38 28/0  G49 15/0
```

## 5. 关键文件

- `engine/modules/agent/editor/editor_view_tools.cpp`
- `specs/tools/editor.toml`
- `engine/modules/agent/register_tools.cpp`（生成）
- `tests/g56_editor_scale_3d.py`
