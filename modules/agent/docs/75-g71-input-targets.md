# 75. G71：SubViewportContainer 坐标映射与多视口键盘/手柄

> 状态：已实现并真机验收。工具面仍为 67 个产品工具 / 12 个能力位。
> 目标：G70 只能按 SubViewport 本地坐标注入鼠标；G71 让调用方直接传 `SubViewportContainer`，并把 key / keys / joypad 也送到目标视口。

## 1. 新增能力

`runtime.input` 的 `viewport` 仍是一个参数，但目标从「只能是 `Viewport`」扩展为：

| 目标 | 坐标空间 | 行为 |
|---|---|---|
| `Viewport` / `SubViewport` | 该视口的 `get_visible_rect().size` | 与 G70 相同，按本地像素注入 |
| `SubViewportContainer`（`stretch=true`） | 容器 `get_size()` | 先按容器归一化，再除以 `stretch_shrink` 映射到子视口本地坐标 |
| `SubViewportContainer`（`stretch=false`） | 容器 `get_size()` | 容器左上角与子视口左上角重合，坐标恒等映射；超出子视口尺寸回 `invalid_params` |

`runtime.capture` / `runtime.pick` 也接受 `SubViewportContainer`，内部解析到它唯一的 `SubViewport` 子节点；返回 `data.viewport` 为实际子视口路径，`data.container` 为容器路径。

键盘/手柄：

- `kind=key`、`keys`、`joypad_button`、`joypad_motion` 现在都接受 `viewport`，事件走该视口的 `Viewport::push_input(event, true)`。
- `kind=action` 仍是全局 `Input::action_press/action_release`，带 `viewport` 回 `invalid_params`。
- `hold_ms` 的定时释放记录目标视口的 `ObjectID`，到点后向同一视口补 release，而不是只发全局 `Input`。

返回新增：

| 字段 | 含义 |
|---|---|
| `viewport` | 实际接收事件的 `Viewport` 路径 |
| `container` | 仅当目标是 `SubViewportContainer` 时出现 |
| `input_space` | `"container"` 或 `"viewport"` |
| `viewport_width/height` | 实际视口像素尺寸 |
| `coordinate_width/height` | 调用方归一化所用的坐标空间尺寸（容器或视口） |

`data.position/from/to` 仍是实际视口本地像素坐标，不是容器坐标。

## 2. 关键实现

- `_resolve_viewport` 统一解析 `Viewport` 与 `SubViewportContainer`；容器必须恰好有一个 `SubViewport` 子节点，0 个回 `not_found`，多个回 `invalid_params`。
- `_resolve_input_target` 在视口之外再记录 `container` 与 `coordinate_size`。
- `_map_input_position` 负责容器坐标到视口坐标：
  - `stretch=true`：`position / max(1, stretch_shrink)`；
  - `stretch=false`：恒等映射，超出子视口尺寸拒绝。
- `_fill_input_target` 统一填 `viewport/container/input_space/viewport_*/coordinate_*`。
- `_send_input_event` 对根视口走 `Input::parse_input_event`，对子视口走 `push_input(event, true)`；鼠标、键盘、手柄共用。
- `TimedRelease` 增加 `ObjectID viewport_id`；`_release_timed` 用 `ObjectDB::get_instance` 找回视口，视口已销毁时退回全局 `Input`。
- 运行时桥的请求带递增 `id`，游戏端点原样回传；编辑器侧只接受匹配 `id` 的响应，超时后迟到的 `runtime.logs` 等旧回包不会串到下一次 `runtime.input`。

## 3. 夹具

`tests/fixtures/g68-project` 新增：

- `HUD/SubContainer`：`SubViewportContainer`，`200x120`，`stretch=true`、`stretch_shrink=2`，子 `ContainerViewport` 为 `100x60`。
- `HUD/SubContainerRaw`：`SubViewportContainer`，`200x120`，`stretch=false`，子 `RawViewport` 为 `60x40`。
- `HUD/SubContainerEmpty`：无 `SubViewport` 子节点的容器，用于验证 `not_found`。
- `HUD/SubContainerMulti`：两个 `SubViewport` 子节点，用于验证 `invalid_params` + `matches=2`。
- 两个主容器内的子视口各有一个 `g71_probe.gd` 节点，记录收到的鼠标、键盘、手柄事件；根 `g68_game.gd` 的 `get_state` 汇总为 `container_probe` / `raw_probe`。

## 4. 验收

| 测试 | 结果 |
|---|---|
| `tests/g71_input_targets.py`（headless 直接端点） | 32/0：容器点击映射到 `(50,30)`、raw 容器恒等映射与越界拒绝、key/keys/joypad、joypad `hold_ms` 定时释放、容器 drag 的 from/to 映射、0/多子视口容器拒绝、action 拒绝、capture/pick 容器解析 |
| 同测试 `--headful` | 33/0（额外验证容器截图 `100x60`） |
| `tests/g71_tool_layer.py`（真编辑器外部桥） | 13/0；`--headless` 13/0 |
| G70 回归（同构建） | 直接 headless 15/0、真窗口 15/0、工具层 10/0 |
| G69 回归（同构建） | 直接 headless 7/0、真窗口 9/0、工具层 7/0 |
| G68 回归（同构建） | 直接 headless 36/0、真窗口 43/0、工具层 30/0 |
| G67 回归（同构建） | 直接 headless 43/0、真窗口 43/0、工具层 17/0 |
| G4 | PASS |

构建：`%TEMP%\g71-build-5.log` EXIT=0（约 47 s）。`python tools/check.py`：67 tools / 12 capabilities / 85 Python files。

工具层 headless 另连跑 3 次，均 13/0（`%TEMP%\g71-tool-repeat-1..3.out`），用于验证请求 `id` 关联后超时旧回包不再串到下一次调用。

## 5. 边界

- `SubViewportContainer` 必须恰好有一个 `SubViewport` 子节点；多个子视口时请直接传目标 `SubViewport` 路径。
- `stretch=false` 时容器只把子视口画在左上角；容器内超出子视口尺寸的位置回 `invalid_params`，不做缩放。
- `key/joypad` 通过 `push_input` 只影响目标视口的 `_input` / GUI / `_unhandled_input`；不会更新全局 `Input` 的 action 状态，`Input.is_action_pressed()` 不会因此变为 true。要验证全局 action，仍用 `kind=action`（不带 `viewport`）。
- `action` 仍是全局输入，不支持 `viewport`；这是 Godot `InputEventAction` 与 `Input` 单例语义决定的，不做假动作状态。
- `runtime.capture/pick` 的 `viewport` 仍必须能解析到真实 `Viewport`（容器会解析到唯一子视口）；离屏纹理、外部窗口、未渲染视口仍不支持。
- 不发送 OS 级事件；不检查目标视口是否可见/被遮挡；`push_input` 是同步注入，不保证游戏在下一帧前处理完。
- `runtime.ui` 仍只处理 `Control`，3D 拾取仍走 `runtime.pick`。

## 6. 代码位置

- 端点：`engine/modules/agent/runtime/runtime_server.cpp` 的 `_resolve_viewport`、`_resolve_input_target`、`_map_input_position`、`_fill_input_target`、`_send_input_event`、`_release_timed` 与 `runtime.input` 分支；`runtime_manager.cpp` 的 `_request` 请求 `id` 关联。
- 状态：`runtime_server.h` 的 `InputTarget`、`TimedRelease.viewport_id`；`runtime_manager.h` 的 `Run.next_request_id`。
- 夹具：`tests/fixtures/g68-project/g68_game.tscn`、`g68_game.gd`、`g71_probe.gd`。
- 测试：`tests/g71_input_targets.py`、`tests/g71_tool_layer.py`。
