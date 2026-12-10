# 102 · G97：`editor.view drag` 的 rotate / scale deterministic drag

> 状态：已实现并真机验收。工具面仍 **117**，能力位仍 **12**；`editor.view` 新增 `gizmo=translate|rotate|scale`，不新增工具。
> 测试：`tests/g97_editor_rotate_scale_drag.py` headless **21/0**（`%TEMP%\g97-test-2.log`），真窗口 **21/0**（`%TEMP%\g97-test-headful-2.log`）。

## 1. 为什么补

G84 给 `editor.view drag` 加了 `deterministic=true`，但只命中 3D 平移箭头，命中后调用既有 `translate`。旋转和缩放虽然已有 `editor.view action=rotate/scale`，agent 仍无法通过一次 deterministic drag 完成“抓住 gizmo 环/缩放手柄并施加变换”；如果只注入鼠标事件，headless 或浮动布局下可能命中不到，也不保证结果。

G97 把 deterministic 命中扩到三类 gizmo，仍然只复用既有 `translate/rotate/scale` 变换，不新写一套数学变换。

## 2. 契约

`specs/tools/editor.toml`：

- 新增 `gizmo`：`translate | rotate | scale`，默认 `translate`，只在 `space=3d && deterministic=true` 时生效；
- `rotation_degrees` / `scale_factor` 不再在契约里给默认值：省略时 deterministic 分支从屏幕拖拽推导，直接 `action=rotate/scale` 仍分别用 15°/1.25；显式传入则优先；
- `deterministic` 说明从“命中平移箭头”改为“命中三类 gizmo 之一”；
- `editor.view` 的 summary 同步；
- 工具仍 T2 / `editor.control` / `dry_run=true` / `editor_only=true`，工具数不变。

## 3. 实现

`engine/modules/agent/editor/editor_view_tools.cpp`：

- 新增 `_gizmo_ring_point()`：按轴取平面的两个基向量，在 `GIZMO_CIRCLE_SIZE` 半径上采样环点；
- deterministic 分支按 `gizmo` 选择命中：
  - `translate`：平移箭头抓取点，`GIZMO_ARROW_OFFSET + GIZMO_ARROW_SIZE * 0.5`；
  - `scale`：缩放手柄抓取点，`GIZMO_SCALE_OFFSET + GIZMO_SCALE_SIZE * 0.5`；
  - `rotate`：每个轴 72 个环采样点，取屏幕距离最小者；
- 命中阈值仍是 16 px；未命中回 `precondition_failed` + `reason=gizmo_not_hit`；
- 命中后复用既有 action：
  - translate：`drag_distance` 显式优先，否则按 `to-from` 在命中轴屏幕方向投影推导；
  - rotate：`rotation_degrees` 显式优先，否则用 `from/to` 相对 gizmo 原点屏幕投影的角差；
  - scale：`scale_factor` 显式优先，否则按命中轴屏幕位移换算世界比例；
- 三者都仍走单 action `UndoRedo`、`dry_run`、`tool_mode_before/after` 与原有错误码；
- `editor.view action=rotate` 的 dry-run 额外返回 `normalized_start`：0° 环上的探测点，方便 agent 先探测再 drag；它不是唯一可拖点。

## 4. 验收

`tests/g97_editor_rotate_scale_drag.py` 复制 `g50-project`，21 项：

- 工具数仍 117，场景/3D 主屏/单选/gizmo 可见；
- rotate dry-run 返回 `normalized_start`；
- `gizmo=rotate` 命中 X 环，`angle_delta` 约 30°，场景基向量改变；undo 恢复；
- scale dry-run 返回 `normalized_start`；
- `gizmo=scale` 命中 X 手柄，`scale_after.x=1.5`，X 基向量长度 1.5，Y/Z 保持 1.0；undo 恢复；
- 省略 `rotation_degrees` / `scale_factor` 时分别推导出非默认角度与非 1.25 倍率，undo 恢复；
- `gizmo=rotate` 在空白处回 `gizmo_not_hit`；
- `gizmo=warp` 由契约 enum 校验回 `invalid_params`。

最终 `G97_RESULT passed=21 failed=0 total=21`。

## 5. 边界

- rotate 命中用屏幕采样，不是引擎 `_transform_gizmo_select()` 的精确射线几何；对 headless/浮动布局更稳，但不覆盖 trackball、屏幕空间旋转和平面旋转的 gizmo 命中。
- scale 只覆盖单轴手柄；多选/平面缩放仍走 `editor.view action=scale` 的直接变换。
- 命中后仍调用既有 `rotate/scale`，不会保存中间鼠标状态；`dry_run` 不写场景、不改 `scene_version`。
- `gizmo` 只影响 3D deterministic drag；2D drag 与普通 3D drag 的注入指针语义不变。
