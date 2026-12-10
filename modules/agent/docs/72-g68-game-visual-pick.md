# 72. G68：可刷新游戏截图、3D 拾取、扩展输入与条件等待

> 状态：已实现并真机验收。工具面 67 个 / 12 个能力位。
> 目标：把 agent 从“能往游戏里发事件”推进到“能看见结果、能点中 3D 物体、能按住/组合/走路径，并等到状态变化再回读”。

## 1. 新增能力

| 能力 | 工具 | 契约 |
|---|---|---|
| 可刷新截图 | `runtime.capture` | T3、editor-only、`runtime.control`、requires `runtime.read`；每次调用都从根视口取新图，写 `user://agent_runs/<run_id>/capture-<ticks>.png`；`save_to` 只接受 `user://agent/` 下的 `.png`；`max_width` 0..4096 等比缩放 |
| 3D 物理拾取 | `runtime.pick` | 从根视口归一化坐标发射 `Camera3D` 射线，调 `PhysicsDirectSpaceState3D::intersect_ray`；返回 `hit/collider_path/collider_class/collider_id/point/normal/distance/shape/face_index`；支持 `collision_mask`、`collide_with_bodies/areas`、`exclude` 路径和 `max_distance` |
| 组合键与手柄 | `runtime.input kind=keys/joypad_button/joypad_motion` | `kind=keys` 一次按下/释放多个 Key；`joy_button` 支持 `a/b/x/y/start/dpad_*/left_shoulder/...` 或数字；`joy_axis` 支持 `left_x/left_y/right_x/right_y/trigger_left/trigger_right` 或数字；`axis_value` -1..1 |
| 按住时长 | `runtime.input hold_ms` | 0..10000 ms；按下后在游戏 `GameEndpoint::poll()` 的到期队列里释放，不阻塞游戏主线程 |
| 路径拖拽 | `runtime.input kind=drag path` | `path` 至少两个归一化点；先 approach 到首点、press，再按点序列注入 motion，最后在末点 release；不传 `path` 时仍走 `from/to/steps` |
| 条件等待 | `runtime.wait` | `mode=frames` 等帧号前进；`mode=milliseconds` 等墙钟；`mode=command` 轮询游戏命令并按 `expected` 子集匹配；`mode=property` 轮询对象属性（`expected={"value": ...}`）；`timeout_ms` 100..60000、`poll_ms` 1..1000 |

## 2. 截图语义

- `RuntimeManager::_query` 的 `capture=true` 不再“只抓第一张”：每次 query 都重新抓图，回包里的 `screenshot.path` 每次不同，便于判断画面是否真的变化。
- 端点 `_capture(params)` 取 `SceneTree::get_root()->get_texture()->get_image()`；headless 没有渲染器，直接回 `unsupported/reason=no_renderer`，不伪造 PNG。
- 默认文件名带 `get_ticks_msec()`，同一进程内连续截图不会互相覆盖。
- `save_to` 是沙箱化逻辑路径：先 `simplify_path()`，必须 `user://agent/` 前缀且 `.png` 结尾，含 `..` 或绝对路径回 `invalid_params`；主程序可用返回的 `absolute_path` 直接读文件。
- `max_width` 只缩不放：`width > max_width` 时按比例 `Image::resize(..., INTERPOLATE_BILINEAR)`；返回实际 `width/height`。
- 截图是“当前帧的渲染结果”，不保证与下一帧业务状态一致；验收要“截图 → 动作 → 再截图/回读状态”，不能只看一张图。

## 3. 拾取语义

1. 取根视口当前 `Camera3D`；没有 current camera 回 `precondition_failed`。
2. `position` 是根视口归一化 `[x, y]`，默认 `[0.5, 0.5]`；内部换成像素坐标。
3. `from = camera.project_ray_origin(screen)`，`to = from + camera.project_ray_normal(screen) * max_distance`。
4. `PhysicsRayQueryParameters3D::create(from, to, mask, exclude)`；`exclude` 里每个路径必须是 `CollisionObject3D`，否则回 `not_found` 并带 `exclude`。
5. `World3D::get_direct_space_state()->intersect_ray(query->get_parameters(), result)`。
6. 命中回 `collider_path`（节点绝对路径）、`collider_class`、`collider_id`、世界坐标 `point`、`normal`、`distance`、`shape`、`face_index`；未命中回 `hit=false`。

`runtime.pick` 只回答“这根射线第一个撞到什么”，不做遮挡/可见性判断，也不发点击。需要点击时，先 `pick` 确认目标，再 `runtime.input kind=mouse_button` 发真实点击，最后用游戏命令回读业务计数。

## 4. 输入扩展

- `kind=keys`：`keys` 是字符串数组，按数组顺序注入；`pressed=false` 按同一顺序释放。组合键场景先按修饰键（如 `Shift`），再按主键（如 `W`），游戏 `_input` 才能看到“Shift 已按住时 W 按下”。
- `kind=joypad_button`：`joy_button` 字符串或数字，注入 `InputEventJoypadButton`；`hold_ms>0` 时按下后登记到期释放。
- `kind=joypad_motion`：`joy_axis` + `axis_value`，注入 `InputEventJoypadMotion`；`axis_value` 服务端再 clamp 到 -1..1。
- `hold_ms` 只对 `key/keys/joypad_button` 生效；到期释放由 `GameEndpoint::poll()` 每帧检查，不能用 `OS::delay_usec` 阻塞游戏。
- `kind=drag` 的 `path` 不传或为空数组时回退到 `from/to`；显式 `path` 至少两点，否则 `invalid_params`。`motion_events` 对路径拖拽等于路径点数（含首点 approach），对线性拖拽等于 `steps+1`。
- 所有输入仍只注入 Godot `InputEvent`，不碰 OS 级全局输入、窗口外坐标或进程内存。

## 5. 等待语义

- `frames`：先读一次 `runtime.state` 记 `start_frame`，之后轮询到 `frame >= start_frame + frames`；返回 `start_frame/end_frame/frames/attempts`。
- `milliseconds`：记 `start_wall_ms`，轮询 `wall_elapsed_ms` 到 `start + milliseconds`；不受 `Engine.time_scale`/冻结影响。
- `command`：循环调用 `runtime.command action=call`；`expected` 是对象，按子集递归匹配返回的 `value`（数字按 1e-6 容差，字符串按内容，数组按长度和逐项）。`expected` 为空表示命令成功即通过。
- `property`：先 `runtime.object action=attach` 拿句柄，再循环 `action=get names=[property]`；`expected` 用 `{"value": ...}` 包住标量，或直接给对象做子集匹配。
- 超时回 `timeout` + `timed_out=true` + `last`（最后一次状态/命令回包），不把“没等到”伪装成成功。
- `runtime.wait` 在编辑器主线程轮询，会阻塞该会话的工具调用；`timeout_ms` 最大 60 s，长动画应优先用 `frames` 或游戏命令条件。
- 第一版不直接等 Godot `signal`/`AnimationPlayer.animation_finished`：这需要游戏端异步响应架构；当前用“轮询命令/属性”覆盖同等效果，文档不把它写成已支持。

## 6. 边界

- 截图默认只覆盖根视口；G69 起可用 `viewport` 指定 `Viewport`/`SubViewport`（见 73），仍不覆盖离屏/外部窗口纹理。
- `pick` 只覆盖 3D 物理；`Area3D` 需要 `collide_with_areas=true`；`Node2D` 自绘、Control 命中仍走 `runtime.ui`；G69 起可用 `viewport` 指定独立相机/物理世界。
- `pick` 不做“屏幕像素颜色拾取”，也不返回材质/贴图 UV；需要视觉判断时用 `runtime.capture`。
- 输入不保证游戏一定消费；`ok=true` 只表示事件已注入。业务成功必须回读 `runtime.command get_state` 或 `runtime.object get`。
- `hold_ms` 的释放发生在后续帧；如果游戏在 hold 期间退出/暂停，队列随 `_release_actions` 清空。
- `runtime.wait` 在 G68 时只支持 frames/milliseconds/command/property，不监听引擎 signal；G94 起 `mode=signal` 在游戏进程内部 watch/poll/unwatch 一次节点信号并返回参数，见 `docs/99`。它仍不保证精确帧对齐，其余模式仍是条件轮询。

## 7. 真机踩坑

- **默认参数会“假装传了空数组”**：工具契约里 `keys/path/from/to` 默认 `[]`，dispatcher 会把默认值填进 `args`。服务端不能用 `params.has("keys")` 判断“用户是否传了组合键”，必须看数组是否非空，否则 `keycode=W` 会被空的 `keys` 覆盖成 `invalid_params`；`path` 同理，空数组要回退到 `from/to`。
- **`expected` 在契约里是 object**：`property` 模式的标量期望不能直接传 float，统一用 `{"value": 0.0}` 包装；`command` 模式仍按返回 `value` 做子集匹配。
- **`runtime.object get` 要 handle 不要 path**：`property` 等待必须先 `attach` 拿句柄，再用 `names` 读属性；直接传 `path/properties` 会得到 `{}` 并最终超时。
- **headless 不能截图**：`_capture` 在 headless 回 `unsupported/no_renderer`；直接测试断言这个拒绝，真窗口测试才断言 PNG、尺寸、刷新路径与 `max_width`。
- **3D fixture 的相机要真的对准目标**：`Camera3D` 在 `(0,2,4)`、`rotation_degrees.x=-8.13`，中心射线在 `z=-3` 处落到 `y≈1`；目标 `StaticBody3D` 前面在 `z=-2.9`，所以 `point.z≈-2.9`、`distance≈7`。相机偏一点，pick 就会先打地面或天空。
- **点击和 pick 要互相验证**：`runtime.pick` 命中 `Target` 之后，再用游戏脚本自己的 `intersect_ray` 在 `_input` 里数 `target_clicks`；两边都命中才说明“工具说命中”和“游戏真的收到点击”一致。
- **截图刷新不能只看文件存在**：`runtime.run query capture=true` 连续两次必须回不同 `path`；只断言“有 screenshot 字段”会把 G67 的旧缓存 bug 放过去。
- **`save_to` 的 `..` 必须先简化再判前缀**：`user://agent/../escape.png` 字面量以 `user://agent/` 开头，只做 `begins_with` 会写到沙箱外；先 `simplify_path()` 再判前缀与 `..`。
- **`runtime.wait mode=property` 的 attach 句柄要释放**：等待成功/超时/进程退出都要 `runtime.object action=release`，否则每次属性等待都在游戏对象表里留一个句柄。

## 8. 验收

| 测试 | 结果 |
|---|---|
| `tests/g68_visual_loop.py`（headless 直接游戏端点） | 36/0（pick 命中/未命中/exclude、按键移动、hold 自动释放、组合键、手柄按键/轴、路径拖拽、点击回读、headless 截图拒绝） |
| `tests/g68_visual_loop.py --headful`（真窗口直接游戏端点） | 43/0（额外覆盖 PNG 落盘、连续截图路径唯一、`max_width`、`save_to` 沙箱） |
| `tests/g68_tool_layer.py`（真编辑器外部桥 → 产品工具） | 30/0（`runtime.capture/pick/wait` 可见，截图刷新，pick，keys/hold/joypad/path drag，frames/milliseconds/command/property 等待与 timeout） |
| G1 L2 / L3 | 32/0、83/0 |
| G2 / G3 / G4 | 103/0、187/0、PASS |
| G64 / G65 | 43/0、69/0 |
| G66 直接 / 工具层 | 60/0、19/0 |
| G67 直接 / 工具层 | 43/0、17/0 |
| C6 游戏三档 | 3/3（read 13 / write 19 / danger 28） |

构建：`%TEMP%\g68-build-7.log` EXIT=0；G68 直接 headless 日志 `%TEMP%\g68-direct-3.out`、真窗口 `%TEMP%\g68-direct-headful-2.out`、工具层 `%TEMP%\g68-tool-7.out`；回归集来自 `g68-build-6.log` 同构建日志 `g68-g1-2.out`、`g68-g1-l2-1.out`、`g68-g2-2.out`、`g68-g3-1.out`、`g68-g4-1.out`、`g68-g64-1.out`、`g68-g65-1.out`、`g68-g66-1.out`、`g68-g66-tool-1.out`、`g68-g67-1.out`、`g68-g67-tool-1.out`、`g68-c6-1.out`；build-7 仅加固 `save_to` 路径简化与 `runtime.wait` 属性句柄释放，G68 三套验收已重跑全绿。

## 9. 代码位置

- 截图/拾取/输入/等待端点：`engine/modules/agent/runtime/runtime_server.cpp` 的 `_capture`、`_handle_pick`、`runtime.input`、`poll`。
- 工具层：`engine/modules/agent/runtime/runtime_manager.cpp` 的 `capture/pick/wait`、`_query` 刷新截图、`input` 参数透传；`runtime_tool.cpp` 的三个入口。
- 契约：`specs/tools/runtime.toml`；生成物 `engine/modules/agent/register_tools.cpp`（67 tools）。
- 夹具：`tests/fixtures/g68-project/` 的 `g68_game.tscn`（Ground/Target/Camera3D/Player）与 `g68_game.gd`（`get_state/reset`、移动/点击/拖拽/手柄计数）。
- 测试：`tests/g68_visual_loop.py`（直接端点）、`tests/g68_tool_layer.py`（产品工具层）。
