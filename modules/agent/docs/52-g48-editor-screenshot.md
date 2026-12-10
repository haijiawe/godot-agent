# G48 编辑器视口截图

目标：补上 v1 的 `render.screenshot` 在编辑器侧的能力，但不新增工具——扩展 `editor.view` 的 `action="screenshot"`，保持“少量高层工具”。

## 入口与参数

`editor.view` 新增：

| 参数 | 类型 | 默认 | 说明 |
|---|---|---|---|
| `action` | string | `state` | 新增值 `screenshot` |
| `space` | string | 当前主屏 | `2d` 或 `3d`；空串按当前主屏推断 |
| `view` | string | `current` | `current/top/front/right/back`；固定视角只支持 3D |
| `save_to` | string | `user://agent/screenshots/editor-<unix>.png` | 只允许 `user://agent/` 下的 `.png`（避免截图覆盖项目资源） |
| `max_width` | int | 1280 | 64..3840；超过则等比缩小 |
| `include_image` | bool | false | true 时在 `data` 增加 `mime=image/png`、`encoding=base64`、`base64`；默认 false 不膨胀 NDJSON |
| `viewport_index` | int | 0 | 0..3，选择 3D 四视口之一 |

`dry_run=true` 只校验参数与路径，返回 `would_capture`、`path`；`include_image=true` 时多回 `would_include_image`，不移动相机、不编码图片、不写文件。

## 实现

- `engine/modules/agent/editor/editor_view_tools.cpp`
  - `_view_rotation`：`top=90/0`、`front=0/0`、`right=0/90`、`back=0/180`（与 G38 相机欧拉角同一约定）。
  - `_view_state_matches`：位置近似 + 三个角度/距离 + `orthogonal`，用于固定视角截图后校验相机恢复。
  - `_default_shot_path`：`Time` 的 unix 秒生成默认 PNG 路径。
  - `_fit_width`：按 `max_width` 等比缩放。
  - `tool_editor_view` 的 `screenshot` 分支：
    1. 解析 `space/view/save_to/max_width/include_image`，`2d` 拒绝固定视角，`save_to` 必须 `.png` 且落在 `user://agent/`，走 `PathSandbox::resolve` 后再做前缀校验。
    2. headless 直接 `precondition_failed` + `reason=no_render_output`，不返回空图。
    3. 3D 用 `Node3DEditorViewport` 改相机，`EditorInterface::get_editor_viewport_3d(index)` 截纹理；2D 用 `get_editor_viewport_2d()`。
    4. 固定视角：保存相机状态 → `set_state` → `get_controller()->update_camera(0)` → `process_events()` + `Main::iteration()` ×2（纹理读上一帧）→ 取图 → 恢复相机 → 校验恢复。
    5. `Image::save_png` 落盘，回读字节数；返回 `space/view/path/absolute_path/width/height/bytes/camera_restored`；`include_image=true` 时再用 `CoreBind::Marshalls::raw_to_base64` 回 `mime/encoding/base64`。
- `specs/tools/editor.toml`：`editor.view` 增加 `space/view/save_to/max_width/include_image`，summary 同步。
- 工具面仍 **59 个产品工具 / 12 个能力位**。

## 验收

- `tests/g48_editor_screenshot.py`（默认 headless）：12 项 0 失败，覆盖工具在场、dry-run、2D 固定视角拒绝、非 PNG/`res://` 路径拒绝、headless `no_render_output`。
- 同脚本 `--headful`：**22 项 0 失败**，覆盖 3D 当前视角 PNG、字节数与文件存在、默认不返回 base64、`include_image` 返回 `image/png` 与 `iVBOR` base64、固定 `top` 截图后相机位置/旋转恢复、2D 当前视角 PNG。
- 编译：`%TEMP%\g48-build-3.log` exit=0；第一次 `g48-build-1.log` 的 `servers/display_server.h` 路径错误已修为 `servers/display/display_server.h`。
- 回归：`g38_editor_view.py` 28/0；G48 未改场景/资源/任务状态机。
- 日志：`%TEMP%\g48-test-headless-2.out`、`%TEMP%\g48-test-headful-2.out`。

## 边界

- headless 没有渲染输出，只能返回 `no_render_output`；真实截图必须在有窗口的编辑器进程里跑。
- 只写 PNG；默认不返回 base64，`include_image=true` 才回 PNG base64，避免普通 NDJSON 回包膨胀。LLM 视觉用法见 [104-g99-llm-vision.md](104-g99-llm-vision.md)。
- 固定视角只对 3D；2D 只截当前视图。
- 截图包含编辑器 gizmo/网格/选中框，是“用户当前看到什么”的证据，不是离屏干净渲染。
- 不改变场景、资源、`scene_version` 或 `UndoRedo`；相机移动是临时 UI 状态，截完恢复。
