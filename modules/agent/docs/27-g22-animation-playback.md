# G22 动画播放

> 后续变化：G23 新增 `engine.object`，当前产品工具为 49；本文保留 G22 收口时的 48 工具证据口径，最新计数见 [28-g23-engine-object.md](28-g23-engine-object.md)。

> 状态：**已完成并真机验收**。新增 `animation.playback` 一个产品工具；产品工具从 47 增至 **48 个 / 12 个能力位**。真机 `tests/g22_animation_playback.py` **33 项 0 失败**；同构建 G1/G2/G3/G11/G14/G15/G16/G17/G18/G19/G20/G21 回归全绿。播放是编辑器预览状态，不写 `UndoRedo`，也不改 `scene_version`。

## 1. 范围与取舍

v1 有 5 个播放类工具：`animation.play`、`animation.seek`、`animation.stop`、`animation.queue`、`animation.blend`。v2 不逐个恢复，用一个 `animation.playback` 的 `action` 入口覆盖前四个；`blend`（默认混合时间）留给后续，因为它是 AnimationPlayer 的混合参数，不是播放动作本身。

| action | 用途 | 必填 | 说明 |
|---|---|---|---|
| `play` | 播放指定动画 | `animation` | 可带 `position_ms` 从指定位置开始 |
| `seek` | 定位当前/指定动画 | `position_ms`，无当前动画时还要 `animation` | 会先 `play` 再 `seek(position, true)` |
| `stop` | 停止播放 | 无 | `keep_state` 控制是否保留已应用的属性状态 |
| `queue` | 入队或清空队列 | `animation`，`clear=true` 时不需要 | `clear=true` 清空队列 |

没有把播放塞进 `animation.mutate`：`mutate` 改的是 `Animation` 资源，必须进 `UndoRedo`、带 `base_version`；播放改的是 `AnimationPlayer` 的运行时状态，撤销它会把“预览”变成“场景修改”，语义不对。因此 `animation.playback` 单独成工具，`dry_run=true`，`undo=false`。

## 2. 契约

| 参数 | 类型 | 必填 | 默认 | 约束 |
|---|---|---|---|---|
| `node` | string | 是 | — | 编辑场景内的逻辑路径，目标必须是 `AnimationPlayer` |
| `action` | string | 否 | `"play"` | `play` / `seek` / `stop` / `queue` |
| `animation` | string | 视 action | — | 动画名，支持 `library/name`；`play`/`queue` 必填，`seek` 无当前动画时必填 |
| `position_ms` | int | 视 action | — | 毫秒；`seek` 必填，`play` 可选；必须 ≥ 0 且不超过动画长度 |
| `keep_state` | bool | 否 | `false` | `stop` 时是否保留属性状态 |
| `clear` | bool | 否 | `false` | `queue` 时清空队列 |

返回字段：

| 字段 | 说明 |
|---|---|
| `node` / `action` | 目标逻辑路径与本次动作 |
| `current` / `playing` / `position` / `position_ms` | 动作后的当前动画、播放状态、播放头（秒/毫秒） |
| `speed_scale` / `queue` | AnimationPlayer 速度与队列快照 |
| `animation` / `length` | 本次目标动画与长度（`stop` 没有目标动画时不返回） |
| `played` / `seeked` / `stopped` / `queued` / `cleared` | 本次动作的成功标记 |
| `position_before` / `current_before` | `stop` 前的播放头与动画；`stop` 会清空 `current`，实际 `position` 回 0 |
| `would_play` / `would_seek` / `would_stop` / `would_queue` / `would_clear` | `dry_run` 的成功标记 |
| `undo_recorded` | 播放动作恒为 `false`；本工具不写撤销栈 |

**为什么位置用 `position_ms` 而不是秒的小数**：v2 的 `ParamType` 只有 `STRING/BOOL/INT/ARRAY/ARRAY_STRING/OBJECT`，没有 `FLOAT`；用整数毫秒可以在不改 Tool ABI 的前提下表达亚秒定位，也避免 JSON 数字归一化成 FLOAT 后的比较误差。

## 3. 实现要点

`engine/modules/agent/animation/animation_tools.cpp`：

1. 复用 `parse_player` 解析编辑场景与 `AnimationPlayer`；复用 `find_clip` 校验动画名与库名，错误回 `not_found` + `available`。
2. `play` 调 `AnimationPlayer::play(StringName(name))`；带 `position_ms` 时再 `seek(seconds, true)`。
3. `seek` 先 `play` 再 `seek`，保证没有当前动画时也能定位；没有当前动画且没有 `animation` 时回 `precondition_failed`。
4. `stop` 调 `AnimationPlayer::stop(keep_state)`；Godot 的 `keep_state` 保留的是已应用属性状态，不是播放头，所以 `stop` 后 `current` 为空、`position` 为 0；回包额外给 `position_before`/`current_before`，不把旧位置伪装成当前值。
5. `queue` 调 `queue(name)`；`clear=true` 调 `clear_queue()`；`queue` 快照是操作后的队列。
6. `dry_run` 只校验参数、动画存在性与范围，返回 `would_*`；不改播放状态、不写撤销栈。
7. `playback_snapshot` 在 `current` 为空时不调用 `get_current_animation_position()`，避免 Godot 对“没有当前动画”打印 `ERROR: AnimationPlayer has no current animation`；`animation.query` 的初始位置也走同一个安全读取。

## 4. 真机验收

`tests/g22_animation_playback.py` 复用 G14 夹具 `g14_scene.tscn`（一个 `AnimationPlayer` + `move` 动画，长度 1 秒），只通过产品工具操作：

| 组 | 断言 |
|---|---|
| 初始状态 | `current=""`、`playing=false`、`position=0` |
| 参数边界 | `play` 缺 `animation`、未知 action、非 AnimationPlayer 节点均 `invalid_params`；未知动画 `not_found` 且 `available` 含 `move` |
| dry-run | `play` 返回 `would_play=true`、`length=1.0`，不启动播放 |
| 播放 | `play` 后 `current="move"`、`playing=true`、`scene_version` 不变 |
| 定位 | `seek position_ms=400` 后 `position≈0.4`、`position_ms≈400`；超过长度回 `invalid_params` 带 `min/max/got` |
| 队列 | `queue` 后队列含 `move`；`clear` dry-run 不清队列；`clear` 真写清空队列 |
| 停止 | `play + position_ms=250` 后 `stop keep_state=true` 得到 `position_before≈0.25`、`current_before="move"`、实际 `current=""`/`position=0`；`stop` 不带 keep 也回 0 |
| 错误 | 未知 action、非 AnimationPlayer 均 `invalid_params` |

结果：**33 passed / 0 failed**，日志 `%TEMP%\g22-final-g22.out`，构建 `%TEMP%\g22-build-3.log`。

同构建回归：

| 测试 | 结果 | 关键口径 / 日志 |
|---|---|---|
| G1 | 83 PASS / 0 | 默认 50 / 只读 22 / 写档 39 / 危险 50，`%TEMP%\g22-final-g1c.out` |
| G2 | 103 PASS / 0 | `product_tool_count=48`，`%TEMP%\g22-final-g2.out` |
| G3 | 187 PASS / 0 | 写档 38 / 只读 22 / 危险（max T2）38，`%TEMP%\g22-final-g3.out` |
| G11 | 44 PASS / 0 | `%TEMP%\g22-reg-g11_workflow.out` |
| G14 | 66 PASS / 0 | `%TEMP%\g22-reg-g14b.out` |
| G15 | 113 PASS / 0 | `%TEMP%\g22-reg-g15_tilemap.out` |
| G16 | 106 PASS / 0 | `%TEMP%\g22-reg-g16_audio.out` |
| G17 | 112 PASS / 0 | `%TEMP%\g22-reg-g17_material.out` |
| G18 | 31 PASS / 0 | `%TEMP%\g22-reg-g18_logs.out` |
| G19 | 38 PASS / 0 | `%TEMP%\g22-reg-g19_script.out` |
| G20 | 50 PASS / 0 | `%TEMP%\g22-reg-g20_engine.out` |
| G21 | 56 PASS / 0 | `%TEMP%\g22-final-g21.out` |

G1/G2/G3/G21 的计数分别改为默认 50 / 产品 48 / 写档 38 / 产品 48；C6 未在本构建复跑，`animation.playback` 是 editor-only，游戏进程工具面不变。

无引擎校验：`python tools/check.py` → `tool-contracts: OK (48 tools, 12 capabilities)`、`python syntax: OK (29 files)`、`checks: OK`。

## 5. 边界

- **不是 AnimationTree**：不读/写 `AnimationTree` 状态机、参数、transition；`AnimationTree` 仍缺。
- **不是 audio 轨道 key**：`animation.mutate` 仍不创建 audio 轨道；音频轨仍需后续补。
- **不写撤销栈**：播放动作不影响场景/资源内容；调用方不要把 `animation.playback` 当成可撤销编辑。
- **不做混合参数**：`blend`（默认混合时间）未覆盖；`queue` 只入队/清空，不做交叉淡入。
- **headless 的播放推进**：真机测试只断言 `current/playing/position` 的即时状态与 seek 回读；没有断言音频输出或渲染帧率。
- **`keep_state` 的语义**：保留 Godot 的属性状态，不保留播放头；需要旧位置时读返回的 `position_before`。

## 6. 打包状态

按用户要求，G22 不生成里程碑发布包。打包冻结，待剩余能力域全部完成并统一验收后再打最终包。

