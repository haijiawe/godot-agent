# G59 — 多选节点 3D 位移、缩放与旋转

> 状态：完成。`editor.view` 的 `translate` / `scale` / `rotate` 支持一次作用于多个选中的 `Node3D`，不新增产品工具，工具面仍 59 个。
> 验收：headless 26/0，真窗口 26/0；G55 17/0、G56 20/0、G57 22/0、G58 24/0、G38 28/0、G49 15/0 同构建回归。

## 1. 入口与参数

| 参数 | 类型 | 默认 | 说明 |
|---|---|---|---|
| `action` | string | `state` | `translate`、`scale` 或 `rotate` |
| `axis` | string | `x` | 单轴 `x/y/z`；平面 `xy/xz/yz`（三种 action 都接受） |
| `translate_distance` | float | `1.0` | 沿轴或平面对角线的世界距离 |
| `scale_factor` | float | `1.25` | 单轴或平面内两个局部轴的倍率 |
| `rotation_degrees` | float | `15.0` | 绕轴或平面法线的旋转角 |
| `viewport_index` | int | `0` | 0..3 |

选中一个节点时保持 G55–G58 的行为：单轴 `translate`/`scale` 仍走视口手柄注入；单轴和平面 `rotate` 都是直接变换。选中多个节点（`get_top_selected_node_list()`）时三种 action 都走直接变换，一次 `UndoRedo` action 覆盖全部节点。

返回在原有字段之外增加：

- `count`：本次作用的顶层 `Node3D` 数量；`multi=true` 表示多于一个。
- `nodes`：多选时每个节点的 `path` 与前后值；位移是全局 `origin`，缩放是局部 `scale`，旋转是局部欧拉角与 `angle_delta`。
- `rotate` 增加 `pivot`：单选时是节点自身 origin，多选时是 gizmo 当前 origin；多选旋转按 `T(pivot) * R * T(-pivot)` 作用到每个节点。
- `plane=true`：`axis` 为 `xy/xz/yz` 时置位；`direct=true`：没有注入鼠标事件。

## 2. 实现路径

1. 用 `EditorSelection::get_top_selected_node_list()` 收集顶层选择，过滤出 `Node3D`；父子同时选中时只处理父节点，避免重复变换。
2. 单选且单轴 `translate`/`scale` 走 G55/G56 的手柄抓取与 press→4 motion→release 注入，行为不变。
3. 其余情况计算一个方向/倍率/旋转基：
   - 位移：单轴取 `gizmo.basis` 对应列，平面取两条平面轴 `u/v` 的对角线，乘 `translate_distance`。
   - 缩放：单轴只乘该局部分量，平面乘两个局部分量，第三轴不变。
   - 旋转：单轴取对应基向量，平面取平面法线；旋转基为 `Basis(axis_world, deg_to_rad(rotation_degrees))`。
4. 用 `EditorUndoRedoManager` 创建一个 action（`Translate` / `Scale` / `Rotate`），对每个节点 `add_do_method`/`add_undo_method`，再 `commit_action()`。
5. `Main::iteration()` 后逐个回读，计算 `delta` 或相对四元数的 `angle_delta`；任一节点变化即 `translated/scaled/rotated=true`。
6. 撤销使用 `editor.undo(agent_only=false)`；三个 action 名都不带 `[agent] ` 前缀。

多选旋转使用 gizmo origin 作为 pivot，与编辑器 gizmo 的旋转中心一致；单选旋转仍绕节点自身 origin，保持 G57 的结果。

## 3. 边界

- 只处理顶层选择中的 `Node3D`；非 `Node3D`（如 `Control`）会被跳过。
- 单轴 `translate`/`scale` 仍是固定距离/倍率，不支持拖拽手势；多选时不再注入鼠标，直接改 transform。
- 缩放作用在节点**局部** scale 分量；父级带旋转时局部轴与世界轴不一定重合。
- 多选旋转统一绕 gizmo origin，不实现 “individual origins” 等 pivot 模式。
- 不做 Shift 追加选择（G60 已由 `click/select_box` 的 `additive` 补上）、任意平面、负倍率/镜像。
- 无选中 `Node3D`、gizmo 隐藏、视口不可用分别返回 `precondition_failed`；非法 `axis` 返回 `invalid_params`。
- `translate_distance` 为 0 或绝对值超过 1000、`scale_factor <= 0`/`> 100`/`= 1`、`rotation_degrees` 为 0 或绝对值超过 180 都会被拒绝。

## 4. 证据

```powershell
& D:\Dev\Python315\python.exe tests\g59_editor_multi_transform.py
& D:\Dev\Python315\python.exe tests\g59_editor_multi_transform.py --headful
```

本机结果：headless `26 passed / 0 failed`（`%TEMP%\g59-test-headless-3.out`），
真窗口 `26 passed / 0 failed`（`%TEMP%\g59-test-headful-2.out`）。

回归（同构建）：

```text
G55 17/0  G56 20/0  G57 22/0  G58 24/0  G38 28/0  G49 15/0
```

## 5. 关键文件

- `engine/modules/agent/editor/editor_view_tools.cpp`
- `specs/tools/editor.toml`
- `engine/modules/agent/register_tools.cpp`（生成）
- `tests/g59_editor_multi_transform.py`
