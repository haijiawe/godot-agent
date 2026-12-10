# 74. G70：向 SubViewport 注入鼠标与 UI 点击

> 状态：G70 已实现并真机验收；G71 又补齐了 `SubViewportContainer` 坐标映射与 key/joypad 目标视口（见 `docs/75`）。工具面仍为 67 个产品工具 / 12 个能力位。
> 目标：G69 能看/拾取 SubViewport，G70 让输入也能落到该视口的局部坐标与 GUI。

## 1. 新增能力

`runtime.input` 新增可选 `viewport`（string，默认 `""`）：

| 行为 | 契约 |
|---|---|
| 适用范围 | G70 只对 `mouse_button`、`mouse_wheel`、`mouse_motion`、`drag` 生效；G71 起 `key`/`keys`/`joypad_button`/`joypad_motion` 也接受，`action` 仍全局 |
| 坐标 | `position`/`from`/`to`/`path` 按目标视口的 `get_visible_rect().size` 归一化，不是主窗口坐标 |
| 注入 | 根视口仍走 `Input::parse_input_event`；非根视口走 `Viewport::push_input(event, true)`，事件按该视口本地坐标处理 |
| 返回 | `data.viewport` 是实际视口路径；`viewport_width/height` 是目标视口尺寸 |

`runtime.ui.click` 同时解除 G67 的根视口限制：Control 属于哪个 `Viewport`，就用哪个视口注入。返回 `data.viewport`；SubViewport 内的 Button/Control 可被路径化点击。

## 2. 指针状态

每个 Viewport 独立保存：

- `last_position`：该视口的上一鼠标位置，motion 的 `relative` 由此计算。
- `mask`：该视口当前的鼠标按键位；`drag` 的“已经按下”检查和 release 都读它。
- `headless_entered`：headless 下是否已向该视口发过 `notify_mouse_entered()`。

这样在根视口按住的左键不会让 SubViewport 的 drag 误判为“已按下”，退出时 `_release_actions()` 也会逐个视口补 release。

## 3. 关键实现

- 解析 `viewport` 与 `runtime.capture/pick` 共用规则：场景树路径，默认根视口，非 `Viewport` 回 `not_found`。
- 根视口：`Input::parse_input_event(event)`，保持 G4/G66/G67 行为。
- 子视口：`viewport->push_input(event, true)`，事件 position/global_position 使用该视口本地坐标；`push_input` 会更新该视口的 GUI hover 并走 `_input → GUI → _unhandled_input`。
- `runtime.ui.click` 用 `control->get_viewport()` 选择目标；`_control_rect()` 得到的中心本来就是该视口画布坐标。
- headless 下对目标视口调用 `notify_mouse_entered()`，否则 `BaseButton` 可能因 `hovering=false` 不触发 `pressed`。

## 4. 夹具

`tests/fixtures/g68-project` 的 `SubViewport` 新增：

- `SubButton`：`Button`，`offset 50,20 → 110,50`（中心 80,35），`text="Sub"`。
- `g68_game.gd` 连接 `SubButton.pressed`，状态命令新增 `sub_button_clicks`。

SubViewport 仍为 `160x90`、`own_world_3d=true`、`UPDATE_ALWAYS`；主场景原有节点不变。

## 5. 验收

| 测试 | 结果 |
|---|---|
| `tests/g70_multiviewport_input.py`（headless 直接端点） | 15/0：SubViewport 点击命中 Button、根视口点击不命中、局部 motion/drag、非法视口、键盘带 viewport 走目标视口（G71 起支持）、`runtime.ui.click` |
| 同测试 `--headful` | 15/0 |
| `tests/g70_tool_layer.py`（真编辑器外部桥） | 10/0；`--headless` 10/0 |
| G67 回归（同构建） | 直接 headless 43/0、真窗口 43/0、工具层 17/0 |
| G68 回归（同构建） | 直接 headless 36/0、真窗口 43/0、工具层 30/0 |
| G69 回归（同构建） | 直接 headless 7/0、真窗口 9/0、工具层 7/0 |
| G4 | PASS |

构建：`%TEMP%\g70-build-1.log` EXIT=0（约 1m33s）。

## 6. 边界

- G70 时只支持场景树里真实存在的 `Viewport`；G71 起 `runtime.input/capture/pick` 也接受 `SubViewportContainer`，自动解析到唯一子视口并映射容器坐标（见 `docs/75`）。
- 只注入 Godot `InputEvent`，不发送 OS 级鼠标/窗口外事件；是否被游戏消费仍要回读状态。
- G70 时键盘、手柄、`action` 不走 `viewport`；G71 起 key/keys/joypad 可走目标视口，`action` 仍全局并拒绝 `viewport`。
- `runtime.ui` 只处理 `Control`；3D 拾取仍走 `runtime.pick`。
- 不检查目标视口是否可见/是否被遮挡；`push_input` 会按 Godot 自己的 GUI 顺序分发。
- `Viewport::push_input` 是同步注入，不保证游戏在下一帧前处理完；需要回读就配合 `runtime.wait` 或 `runtime.step`。

## 7. 代码位置

- 端点：`engine/modules/agent/runtime/runtime_server.cpp` 的 `_resolve_viewport`、`_pointer_state`、`_send_input_event`、`_handle_ui` 与 `runtime.input` 分支（G71 起 `_resolve_viewport` 也接受容器）。
- 状态：`runtime_server.h` 的 `PointerState` / `pointer_states`。
- 工具层：`runtime_manager.cpp` 的 `RuntimeManager::input` 透传 `viewport`。
- 契约：`specs/tools/runtime.toml`；生成物 `engine/modules/agent/register_tools.cpp`（67 tools）。
- 测试：`tests/g70_multiviewport_input.py`、`tests/g70_tool_layer.py`。
