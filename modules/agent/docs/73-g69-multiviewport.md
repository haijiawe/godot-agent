# 73. G69：指定 Viewport / SubViewport 的截图与 3D 拾取

> 状态：已实现并真机验收。工具面仍为 67 个产品工具 / 12 个能力位。
> 目标：让 agent 不只会看主窗口，也能看游戏里的独立视口，并在该视口的相机/物理世界里做拾取。

## 1. 新增参数

`runtime.capture` 与 `runtime.pick` 都增加可选参数：

| 参数 | 类型 | 默认 | 含义 |
|---|---|---|---|
| `viewport` | string | `""` | 游戏场景树里的 `Viewport` 路径；空串表示根视口 |

- `runtime.capture viewport=/root/Game/SubViewport`：抓该视口的纹理。
- `runtime.pick viewport=/root/Game/SubViewport`：用该视口的 `Camera3D` 和 `World3D` 发射射线。
- 返回 `data.viewport`：实际使用的视口路径，便于回读/审计。
- `viewport` 必须是 `Viewport`（含 `SubViewport`/`Window`），传 `Node3D`/`Control` 回 `not_found`。

## 2. 截图语义

1. 解析 `viewport`，默认根视口。
2. 取 `viewport->get_texture()->get_image()`；`SubViewport` 需要 `render_target_update_mode=4`（`UPDATE_ALWAYS`）才会持续渲染。
3. `max_width`、`save_to`、默认唯一文件名与根视口截图共用同一套逻辑。
4. 返回的 `width/height` 是目标视口的实际尺寸，不是主窗口尺寸。
5. headless 仍回 `unsupported/reason=no_renderer`；`SubViewport` 截图同样需要真渲染器。
6. 只抓已渲染的 `Viewport` 纹理；离屏、尚未渲染、被销毁的视口不会伪造图像。

## 3. 拾取语义

1. 解析 `viewport`，默认根视口。
2. `position` 是**该视口**的归一化坐标，不是主窗口坐标。
3. `camera = viewport->get_camera_3d()`；没有 current camera 回 `precondition_failed`。
4. `world = viewport->find_world_3d()`：优先自己的 `World3D`，否则沿父视口找；这是 `SubViewport` 能拾取自己物理世界的关键。
5. 后续仍走 `Camera3D::project_ray_origin/normal` + `PhysicsRayQueryParameters3D` + `intersect_ray`。
6. 返回 `data.viewport`、`camera_path`、`viewport_width/height` 以及命中信息。

`SubViewport` 的 `own_world_3d=true` 在刚创建时，`get_world_3d()` 可能为空；必须用 `find_world_3d()` 才能拿到已建立的世界。这是 G69 真机踩到的坑。

## 4. 夹具

`tests/fixtures/g68-project` 新增：

- `SubViewport`：`size=160x90`、`render_target_update_mode=4`、`own_world_3d=true`。
- `SubCamera`：位于 `(0,1,3)`，`current=true`。
- `SubTarget`：`StaticBody3D`，位于 `(0,1,0)`，带 `BoxShape3D`/`BoxMesh`。

主场景的 `Ground/Target/Camera3D/Player` 保持不变，因此 G68 回归仍用根视口。

## 5. 验收

| 测试 | 结果 |
|---|---|
| `tests/g69_multiviewport.py`（headless 直接端点） | 7/0：根视口 pick、SubViewport pick、视口路径、非法视口、headless 截图拒绝 |
| 同测试 `--headful` | 9/0：额外覆盖根视口截图、SubViewport 160×90 截图、非法视口截图 |
| `tests/g69_tool_layer.py`（真编辑器外部桥） | 7/0：产品工具层 `runtime.pick/capture` 的 SubViewport 参数、尺寸与非法路径 |
| G68 回归（同构建） | 直接 headless 36/0、真窗口 43/0、工具层 30/0 |

构建：`%TEMP%\g69-build-2.log` EXIT=0（约 37 s；`g69-build-1.log` 是 `get_world_3d` 失败前的首次编译）。

## 6. 边界

- 只支持场景树里真实存在的 `Viewport`；不能抓离屏纹理、`ViewportTexture` 资源或外部窗口。
- `SubViewport` 必须持续渲染（`UPDATE_ALWAYS`）或在截图前手动 `render_target_update_mode=UPDATE_ONCE`；否则可能拿到旧帧/空图。
- 截图不保证与下一帧业务状态一致；仍需“截图 → 动作 → 回读”。
- pick 仍只回答 3D 物理第一个命中；不做像素颜色、UV、遮挡可见性，也不发点击。
- 多视口的输入由 G70 补齐：`runtime.input` 与 `runtime.ui.click` 可按目标视口注入本地坐标；G69 本身只做截图与拾取。G70 的 `viewport` 最初只作用于鼠标类 kind，G71 起 key/keys/joypad 也可走目标视口，`action` 仍全局（见 `docs/75`）。

## 7. 代码位置

- 端点：`engine/modules/agent/runtime/runtime_server.cpp` 的 `_capture`、`_handle_pick`。
- 工具层：`runtime_manager.cpp` 的 `capture/pick` 参数透传；`runtime_tool.cpp` 两个入口。
- 契约：`specs/tools/runtime.toml`；生成物 `engine/modules/agent/register_tools.cpp`（67 tools）。
- 夹具：`tests/fixtures/g68-project/g68_game.tscn` 的 `SubViewport/SubCamera/SubTarget`。
- 测试：`tests/g69_multiviewport.py`、`tests/g69_tool_layer.py`。
