# G57 — 3D 沿轴旋转

> 状态：完成。`editor.view` 新增 `rotate` 动作，不新增产品工具，工具面仍 59 个。
> 验收：headless 22/0，真窗口 22/0；G55、G56、G54、G38、G49 同构建回归全绿。

## 1. 入口与参数

| 参数 | 类型 | 默认 | 说明 |
|---|---|---|---|
| `action` | string | `state` | 取 `rotate` |
| `axis` | string | `x` | `x` / `y` / `z`，gizmo 当前基的轴 |
| `rotation_degrees` | float | `15` | 非零、绝对值 `<= 180`、有限 |
| `viewport_index` | int | `0` | 0..3；校验对应 3D 视口与 gizmo 可见 |

返回：

- `rotation_before` / `rotation_after`：节点局部 `rotation_degrees`（`[x,y,z]`）。
- `angle_delta`：按旋转前后基计算的带符号世界轴角度，负值表示反向。
- `rotated`：`|angle_delta| > 0.01`。
- `tool_mode`：动作不切换 2D/3D 工具模式，原样返回当前 3D 工具。
- dry-run 返回 `would_rotate`，不改节点、不改场景版本、不写撤销栈。

## 2. 实现路径

1. 要求 3D 主屏幕、对应 `Node3DEditorViewport` 可用、`get_single_selected_node()` 恰好一个 `Node3D`。
2. 检查 `transform_gizmo` 可见；`Node3DEditor::update_transform_gizmo()` 后读 `get_gizmo_transform()`。
3. 取 `axis_world = gizmo.basis.get_column(axis).normalized()`。因此全局坐标模式绕世界轴，局部坐标模式绕节点当前 gizmo 轴。
4. 读 `selected->get_global_transform()` 作为 `before`，用
   `after.basis = Basis(axis_world, deg_to_rad(rotation_degrees)) * before.basis`
   得到 `after`，平移与缩放保持不变。
5. 通过 `EditorUndoRedoManager` 提交 action `Rotate`：`do` 写 `after`，`undo` 写 `before`，`commit_action()` 执行并刷新编辑器。
6. `Main::iteration()` 后回读全局基，用相对四元数计算 `angle_delta`，并按 `axis_world` 点积定符号。
7. 撤销使用 `editor.undo(agent_only=false)`；action 名不带 `[agent] ` 前缀。

没有沿用 G55/G56 的鼠标注入：旋转环的轴命中依赖近侧射线，第一次 motion 会被引擎当作累计基线，屏幕弧长到相机平面角度还受透视影响；第一版实测 X/Y 串到同一环、Z 不动，且 30° 只得到 22.5°。直接旋转 + `UndoRedo` 的参数和结果确定，也避免临时切换工具模式。

## 3. 边界

- G57 只做单节点、单轴、`|角度| <= 180°`；平面轴与多选旋转由 G59 补齐（见 [63](63-g59-editor-multi-transform.md)），仍不做拖拽手势与任意轴。
- `axis` 不是 `x/y/z`、角度为 0、超过 180° 或非有限值，返回 `invalid_params`。
- 没有单选 `Node3D`、gizmo 隐藏、视口不可用，返回 `precondition_failed`。
- `angle_delta` 是世界轴旋转量；父级带旋转时，局部 `rotation_after` 的欧拉分量不一定等于请求角度。
- 旋转进入编辑器撤销栈并推进 `scene_version`，不会自动保存场景。

## 4. 证据

```powershell
& D:\Dev\Python315\python.exe tests\g57_editor_rotate_3d.py
& D:\Dev\Python315\python.exe tests\g57_editor_rotate_3d.py --headful
```

本机结果：headless `22 passed / 0 failed`（`%TEMP%\g57-test-headless-1.out`），
真窗口 `22 passed / 0 failed`（`%TEMP%\g57-test-headful-1.out`）。

回归：

```text
G55 17/0  G56 20/0  G54 12/0  G38 28/0  G49 15/0
```

## 5. 关键文件

- `engine/modules/agent/editor/editor_view_tools.cpp`
- `specs/tools/editor.toml`
- `engine/modules/agent/register_tools.cpp`（生成）
- `tests/g57_editor_rotate_3d.py`
