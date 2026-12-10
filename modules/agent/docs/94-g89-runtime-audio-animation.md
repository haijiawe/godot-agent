# G89：运行时音频与动画

> 状态：已实现并真机验收。工具面 **111 → 113**，能力位仍 **12**，
> T1 38 / T2 49 / T3 24 → **26**。
> 新增 `runtime.audio` 与 `runtime.animation`，把游戏进程里的音频总线、
> 播放器与 AnimationPlayer 从“只能走 `runtime.object` 调方法”提升为可发现、
> 可回读、可 dry-run 的语义工具。

## 1. 为什么补这一刀

G88 之后，runtime 域已有输入、UI、截图、3D 拾取、SceneTree、对象层、命令桥、
性能采样、多人/XR 和受限脚本；但游戏里的音频与动画仍有两个空洞：

- `audio.query/mutate/playback` 只在编辑器进程工作，游戏里的总线/播放器只能靠
  `runtime.object` 逐对象 `call`，没有统一快照，也没有“先预览再确认”；
- `animation.playback` 同样只在编辑器；游戏角色/UI 的 AnimationPlayer 没有
  按路径查询和 play/seek/stop/queue 的窄口。

这两个域都是高频运行期操作，且不需要恢复 v1 的低层工具。G89 各加一个工具，
保持“语义工具 + 通用导轨 + 窄口”。

## 2. `runtime.audio`

### 2.1 契约

- T3、`runtime.control`、requires `runtime.read`、`dry_run`、`editor_only`；
- 参数：`run_id`、`action=state|bus|play|stop`、`bus`、`volume_db`、`mute`、
  `solo`、`bypass`、`player`、`stream`、`from_position`、`player_bus`、`timeout_ms`；
- `state` 是只读，不需要确认；`bus/play/stop` 非 dry-run 必须确认。

### 2.2 `state`

返回：

- `mix_rate`、`speaker_mode`、`bus_count`；
- `buses`：每条的 `index/name/volume_db/mute/solo/bypass/send`；
- `players`：从 `/root` 递归收集的 `AudioStreamPlayer`、`AudioStreamPlayer2D`、
  `AudioStreamPlayer3D`，每项带 `path/name/class/playing/stream/stream_class/
  has_stream/volume_db/pitch_scale/bus/position`；
- `player_count`、`scanned_nodes`。

上限是 64 个播放器或扫描 4096 个节点，避免大场景把快照撑爆。

### 2.3 `bus`

按名称找 `AudioServer` 总线；只写调用方给出的字段：

- `volume_db` 在服务端夹到 `-80..24`；
- `mute`、`solo`、`bypass` 分别走 `set_bus_mute/solo/bypass_effects`；
- 返回 `before/after`（深拷贝，避免 Godot Dictionary 引用共享）与写后 `state`；
- 未确认返回 `confirmation_required`，`dry_run` 只返回 `would_apply=true`；
- 总线不存在返回 `not_found` 并带 `available`。

### 2.4 `play` / `stop`

- `player` 是游戏场景里的逻辑路径；不是三种播放器之一返回 `invalid_params`；
- `play` 可带 `stream`（只接受 `res://`，加载后必须是 `AudioStream`）、
  `player_bus`（必须已存在）和 `from_position`；
- 播放器已有流但没有 `stream` 参数时直接播放现有流；没有流返回
  `precondition_failed`；`has_stream` 与 `stream` 路径分开返回，避免
  `AudioStreamGenerator` 这类内嵌资源路径为空被误判为“没有流”；
- `stop` 调 `stop()`；`play/stop` 都回 `before/after` 和 `playing`。

## 3. `runtime.animation`

### 3.1 契约

- T3、`runtime.control`、requires `runtime.read`、`dry_run`、`editor_only`；
- 参数：`run_id`、`action=state|play|seek|stop|queue`、`player`、`animation`、
  `position`、`speed`、`blend`、`from_end`、`keep_state`、`timeout_ms`；
- `state` 只读；其它 action 非 dry-run 必须确认。

### 3.2 `state`

从 `/root` 递归收集 `AnimationPlayer`，最多 64 个、扫描 4096 个节点。每项：

- `path/name/class`；
- `current_animation/playing/position/length/speed_scale/default_blend_time/root_node`；
- `animations`（`get_animation_list` 的字符串数组）与 `animation_count`。

### 3.3 写入

- `play`：要求 `animation` 存在，调 `play(name, blend, speed, from_end)`；
- `seek`：调 `seek(position, true)`；
- `stop`：调 `stop(keep_state)`；
- `queue`：要求 `animation` 存在，调 `queue(name)`；
- 成功返回 `before/after`；动画不存在返回 `not_found` 并带 `available`；
- `dry_run` 只返回 `would_<action>=true`，不改播放状态。

`seek` 的 `position` 以秒为单位，不做循环取模；超出动画长度时由
`AnimationPlayer` 自己处理，调用方应回读 `after.position`。

## 4. 实现位置

- 契约：`specs/tools/runtime.toml`；
- 注册：`engine/modules/agent/register_tools.cpp`（生成物，113 工具）；
- 工具层：`engine/modules/agent/runtime/runtime_tool.{h,cpp}`；
- 转发与参数收敛：`engine/modules/agent/runtime/runtime_manager.{h,cpp}`；
- 游戏端点：`engine/modules/agent/runtime/runtime_server.{h,cpp}` 的
  `_handle_audio()` / `_handle_animation()`；
- 夹具与测试：`tests/fixtures/g89-project/`、`tests/g89_runtime_audio_animation.py`。

运行期修改不进 `UndoRedo`，也不改 `scene_version`；`runtime.audio/animation`
是活进程控制，不是编辑器场景编辑。确认门在工具层，游戏端点只执行已确认的请求。

## 5. 构建与验收

构建（`D:\godot-master\godot-master`）：

```powershell
$env:PYTHONPATH="$env:TEMP\scons_pkg"
& D:\Dev\Python315\python.exe -c "import sys; from SCons.Script import main; sys.exit(main())" `
  platform=windows target=editor module_agenthost_enabled=no module_agent_enabled=yes accesskit=no d3d12=no -j6
```

- 首次构建 `%TEMP%\g89-build-1.log` 失败：`AudioStream` 头文件实际在
  `scene/resources/audio/audio_stream.h`；改正后 `%TEMP%\g89-build-2.log` 通过。
- 之后修正两处实现：`Dictionary after = before` 改成深拷贝；播放器用
  `has_stream` 而不是空的 `stream` 路径判断。`%TEMP%\g89-build-4.log` EXIT=0。
- `template_debug` 重建 `%TEMP%\g89-template-1.log`，EXIT=0，产物
  80,110,080 bytes。

真机结果：

| 项 | 结果 |
|---|---|
| `tests/g89_runtime_audio_animation.py` | **29 / 0**（`%TEMP%\g89-test-2.log`） |
| `tests/g64_fourteen_capabilities.py` | **53 / 0**（113 工具口径） |
| `tests/g65_unified_object.py` | **75 / 0** |
| `tests/g76_tools.py` | **167 / 0** |
| `tests/g80_network.py` | **21 / 0** |
| `tests/g88_engine_surface.py` | **44 / 0**（113 工具口径） |
| `tests/g81_export_agent.py` | **14 / 0**（新 `template_debug`） |
| `tools/check.py` | **113 tools / 12 capabilities / 99 Python files**，OK |

G89 测试覆盖：工具可见性、游戏启动、Master 总线快照、播放器快照与内嵌流、
bus dry-run/确认门/写入回读/不存在总线、播放 dry-run/确认门/播放/停止/
非播放器拒绝、AnimationPlayer 快照与动画列表、play dry-run/确认门/播放/
动画名回读、seek 回读、stop、缺失动画拒绝。

## 6. 未覆盖 / 已知边界

- 只支持 `AudioStreamPlayer` / `AudioStreamPlayer2D` / `AudioStreamPlayer3D`；
  不支持 `AudioListener`、`AudioEffect` 链的实时增删，也不做音频总线布局保存。
- `state` 最多返回 64 个播放器/AnimationPlayer，扫描上限 4096 个节点；更大的
  场景需要按路径单独查询或改用 `runtime.object`。
- `runtime.animation` 只覆盖 `AnimationPlayer`，不覆盖 `AnimationTree` 的参数/
  travel；树控制仍用 `runtime.object` 或游戏命令。
- `play` 不做脚本级“等待播放结束”，需要调用方用 `runtime.wait` 轮询
  `playing` 或 `position`。
- 运行期改动不持久化；游戏退出即丢失，不写回 `.tscn`/`.tres`。
- 超时仍是 RPC 等待上限，不是对游戏主线程的抢占式超时。
