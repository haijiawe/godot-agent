# G58 — 3D 平面位移与缩放

> 状态：完成。`editor.view` 的 `translate` / `scale` 扩展 `axis=xy|xz|yz`，不新增产品工具，工具面仍 59 个。
> 验收：headless 24/0，真窗口 24/0；G55、G56、G57 同构建回归全绿。

## 1. 入口与参数

| 参数 | 类型 | 默认 | 说明 |
|---|---|---|---|
| `action` | string | `state` | `translate` 或 `scale` |
| `axis` | string | `x` | 单轴 `x/y/z`；平面 `xy/xz/yz` |
| `translate_distance` | float | `1.0` | 平面位移时沿平面手柄对角线的世界距离 |
| `scale_factor` | float | `1.25` | 平面缩放时两个轴各自的局部倍率 |
| `viewport_index` | int | `0` | 0..3 |

返回在单轴字段之外增加：

- `plane=true`、`direct=true`：平面操作走直接变换，不注入鼠标事件。
- `translate`：`before/after/delta` 为全局 origin，`delta` 长度等于 `|translate_distance|`。
- `scale`：`scale_before/scale_after/delta` 为节点局部 `scale`，平面内两个分量各乘以 `scale_factor`。
- dry-run 返回 `would_translate` / `would_scale`，不改节点、不改场景版本、不写撤销栈。

## 2. 实现路径

1. 解析 `axis`：单轴走 G55/G56 的 gizmo 抓取点与鼠标注入；`xy/xz/yz` 进入平面分支。
2. 平面位移取 `Node3DEditor::get_gizmo_transform()` 的两条平面轴 `u/v`，偏移
   `(u + v).normalized() * translate_distance`，加到选中节点的全局 origin。
3. 平面缩放直接把 `axis` 包含的局部 scale 分量乘以 `scale_factor`，第三轴不变。
4. 两者都通过 `EditorUndoRedoManager` 提交：位移 action `Translate`，缩放 action `Scale`；`do` 写 `after`，`undo` 写 `before`。
5. 撤销使用 `editor.undo(agent_only=false)`，action 名不带 `[agent] ` 前缀。
6. 单轴仍保留 G55/G56 的视口手势，因此同一 action 同时覆盖“手柄拖拽”和“平面直接变换”。

平面分支没有沿用鼠标注入：平面手柄在正对相机时会退化成一条线，且平面缩放的屏幕距离到倍率映射受透视影响；实测 `scale_factor=1.5` 只得到 X `1.395` / Y `1.307`。直接变换的结果与参数一致，也不依赖相机角度。

## 3. 边界

- 平面只支持 `xy/xz/yz`；旋转仍只有单轴 `x/y/z`，没有平面旋转。
- G58 平面分支只做单节点；多选由 G59 扩展到全部顶层选中节点（见 [63](63-g59-editor-multi-transform.md)）。
- 平面位移方向是平面两条 gizmo 轴的对角线，符号跟随当前 gizmo 基；返回 `delta` 为准。
- 平面缩放作用于节点**局部** scale 分量；父级带旋转时，局部轴与世界轴不一定重合。
- 不做任意平面、负倍率/镜像；Shift 追加由 G60 的 `click/select_box additive` 补上（不含变换参数）。
- `translate_distance` 为 0、绝对值超过 1000，或 `scale_factor <= 0`、`> 100`、等于 1，返回 `invalid_params`。
- 没有单选 `Node3D`、gizmo 隐藏、视口不可用，返回 `precondition_failed`。

## 4. 证据

```powershell
& D:\Dev\Python315\python.exe tests\g58_editor_plane_transform.py
& D:\Dev\Python315\python.exe tests\g58_editor_plane_transform.py --headful
```

本机结果：headless `24 passed / 0 failed`（`%TEMP%\g58-test-headless-1.out`），
真窗口 `24 passed / 0 failed`（`%TEMP%\g58-test-headful-1.out`）。

回归：

```text
G55 17/0  G56 20/0  G57 22/0
```

## 5. 关键文件

- `engine/modules/agent/editor/editor_view_tools.cpp`
- `specs/tools/editor.toml`
- `engine/modules/agent/register_tools.cpp`（生成）
- `tests/g58_editor_plane_transform.py`
