# G54 2D 视口缩放

目标：补上 2D 编辑器视口只能点击/框选/拖拽、不能缩放的缺口。仍不新增工具——扩展 `editor.view` 的 `zoom` action，用归一化坐标向 2D 视口注入滚轮事件。

## 1. 契约

`editor.view` 新增 `action="zoom"`，复用已有参数：

| 参数 | 类型 | 默认 | 说明 |
|---|---|---|---|
| `space` | string | `2d` | 只接受 `2d`；`3d` 返回 `unsupported` |
| `steps` | int | 1 | 滚轮档数，非零，-16..16；正数放大、负数缩小 |
| `x` / `y` | float | 0.5 | 缩放锚点，0..1 归一化视口坐标 |

返回：`space`、`steps`、`point`、`zoom_before`、`zoom_after`、`zoomed`。`dry_run` 返回 `would_zoom` 与 `zoom_before`，不注入事件。

## 2. 实现

- `engine/modules/agent/editor/editor_view_tools.cpp`
  - `actions[]` 增加 `"zoom"`。
  - 新增 `_emit_wheel(Control*, Point2, bool up)`：构造 `InputEventMouseButton`，`WHEEL_UP`/`WHEEL_DOWN`、`pressed=true`、`factor=1.0`，向 2D 视口 surface 的 `gui_input` 发信号。
  - `zoom` 分支复用 `_viewport_surface("2d", 0, data)` 与 `_normalized`；`steps` 为 0 返回 `invalid_params`，`x/y` 越界返回 `invalid_params`。
  - 实际执行按 `abs(steps)` 逐个注入滚轮，`Main::iteration()` 后用公开的 `CanvasItemEditor::get_zoom()` 回读。
  - 默认 `space` 为空时按 `2d` 处理；`3d` 明确返回 `unsupported` 与 `expected="2d"`。
- `specs/tools/editor.toml`：`editor.view` summary 增加 “2D zoom”，新增 `steps` 参数（`default=1`，`min=-16`，`max=16`）。
- 工具面仍 **59 个产品工具 / 12 个能力位**。

## 3. 测试

`tests/g54_editor_zoom.py` 使用 G49 夹具，headless 与 `--headful` 各 12 项：

- 工具数仍 59；打开 `g49_scene.tscn`、切 2D、focus。
- `state` 的 `zoom_2d` 是正数。
- `steps=2` dry-run 返回 `would_zoom` 且 `zoom_before` 与当前一致，真实 zoom 不变。
- 实际 `steps=2` 后 `zoom_after > zoom_before` 且 `zoomed=true`；`steps=-2` 回到原值（容差 2%）。
- `space="3d"` 返回 `unsupported`；`steps=0` 返回 `invalid_params`；`x=1.5` 返回 `invalid_params` 且 `param="x/y"`。

结果：headless 12/0、真窗口 12/0。日志 `%TEMP%\g54-test-2.out`、`%TEMP%\g54-test-headful-1.out`；构建 `%TEMP%\g54-build-2.log`。回归 G49 15/0、G50 11/0、G51 16/0、G52 13/0、G38 28/0。

## 4. 边界

- 只支持 2D 视口。3D 缩放没有走 `Node3DEditorViewport` 的滚轮/相机路径，明确返回 `unsupported`。
- 走编辑器现有 `ViewPanner` 的滚轮缩放路径，不直接调用 private 的 `CanvasItemEditor::_update_zoom`；缩放范围和锚点行为由编辑器决定，工具只报告前后值。
- 缩放不写 `UndoRedo`、不改 `scene_version`，属于视图状态，不是场景修改。
- `steps` 的绝对值上限 16，避免一次调用向视口注入过多事件。
