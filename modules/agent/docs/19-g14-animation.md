# 19 · G14 高层动画读写

> 状态：**已实现并验收，66 PASS / 0 FAIL**（`%TEMP%\g14-animation-9.out`；构建日志 `%TEMP%\g14-build-4.log`，`BUILD_EXIT=0`，30.65 s）。
> 范围：`animation.query` / `animation.mutate` 两个产品工具；不做 v1 的 11 个低层动画工具，也不做播放控制。

## 1. 为什么是两条工具

v1 的 animation 域是 11 个“一个动作一个工具”的条目。v2 的定位是“少工具 + 批量操作 + 明确返回”，所以 G14 只做两条：

| 工具 | 能力位 / 档位 | 职责 |
|---|---|---|
| `animation.query` | `scene.read` / T1 / editor-only | 读 AnimationPlayer 的动画列表、当前播放状态、指定动画的轨道与关键帧 |
| `animation.mutate` | `scene.write` / T2 / undo / dry-run / editor-only | 创建/更新/删除动画，批量增删改轨道与关键帧，整批一个 `UndoRedo` action |

没有做 `animation.play/seek/stop/queue/blend`。G14 的目标是**动画数据可编辑**，不是播放控制；试播仍走编辑器或 `runtime.*`。

## 2. 工具契约

### 2.1 `animation.query`

参数：

- `node`（必填）：`AnimationPlayer` 的逻辑路径，如 `/root/Main/AnimationPlayer`；
- `animation`（可选）：`library/name` 或裸 `name`；缺省只返回列表与播放状态；
- `include_keys`（可选，默认 true）：false 时轨道只返回 `key_count`，不展开关键帧。

返回顶层：`node / scene_version / animations / animations_truncated / current / playing / position / speed_scale / default_blend_time / queue`。

指定 `animation` 时追加 `data.animation`：

- `name / library / animation / length / loop_mode / step / track_count / tracks / truncated`；
- 每个 track：`index / type / path / interpolation / loop_wrap / enabled / imported / key_count / keys`；
- 每个 key：`index / time / transition / value`。

限额：256 个动画、512 个轨道、每轨道 512 个关键帧、总关键帧 4096；超限置 `truncated` 并给 warning。动画列表超过 256 时 `animations_truncated=true`，不静默截断。

### 2.2 `animation.mutate`

参数：`node`、`animation`、`operations`、可选 `base_version`（int，≥1，用于乐观并发）。

`operations` 是数组，单次最多 256 个 operation；每个 operation 最多 512 个 key。支持：

| op | 关键字段 | 约束 |
|---|---|---|
| `create` | `length / loop_mode / step` | 必须是第一条；目标动画不存在；可创建默认库或 `library/name` 指定库 |
| `set` | `length / loop_mode / step` | 修改已有动画 |
| `track.add` | `type / path / at / interpolation / loop_wrap / enabled / keys` | `type` 支持 value/position/rotation/scale/blend_shape/method/bezier/audio/animation |
| `track.update` | `track / path / interpolation / loop_wrap / enabled / imported` | 按 track index |
| `track.remove` | `track` | 按 track index |
| `key.insert` | `track / keys` | keys 可带 `time / value / transition` |
| `key.update` | `track / key / value / transition / time` | 按 key index 或精确 time |
| `key.remove` | `track / key` 或 `track / time` | 按 key index 或精确 time |
| `delete` | 无 | 必须是唯一 operation |

值转换：

- position / scale：`[x,y,z]` → `Vector3`；
- rotation：`[x,y,z,w]` → `Quaternion`；
- blend_shape：数字；
- method：`{method, args}`；
- bezier：`value + in_handle/out_handle` 或 5 元素数组；
- animation：`{animation}`；
- audio 轨道可以 `track.add`，但 `key.insert` 明确返回 `unsupported`。

`dry_run=true` 会完整解析、校验并构造 after 副本，但不写 live animation；返回 `summary`、`would_create`（delete 为 `would_delete`）与 `undo_recorded=false`。成功返回 `node / animation / created / deleted / changed / operation_count / undo_recorded / scene_version / undo_seq`，非 delete 另有 `summary`。

## 3. 撤销与库语义

- 编辑前复制 before，编辑在 after 副本上完成；提交时用 `AnimationLibrary::add_animation` 替换目标条目。`undo` 加回 before，`redo` 加回 after；
- create 时目标库不存在会先创建 `AnimationLibrary` 并 `add_animation_library`；undo 先 `remove_animation` 再 `remove_animation_library`，顺序保证默认空库也能撤销；
- delete 时 `undo` 用 `add_animation` 加回原对象；`redo` 再 remove；
- action 名固定为 `Agent: animation.mutate`，所以 `editor.undo(agent_only=true)` 能识别；
- 只允许编辑器进程；没有 `EditorUndoRedoManager` 返回 `precondition_failed`。

## 4. 真机验收

夹具 `tests/fixtures/g14-project`：

- `g14_scene.tscn`：`Main` + `Sprite2D` + `AnimationPlayer`；默认库有 `move`，length 1.0，value 轨道 `Sprite2D:position`，2 个 key；
- `g14_empty.tscn`：只有 `AnimationPlayer`，没有动画库，用于默认空库 create/undo/redo。

驱动 `tests/g14_animation.py`，覆盖：

- 打开场景、列动画、scene_version、指定动画的轨道与关键帧；
- dry-run 报告 2 轨道/1 新增轨道，且不改 live 数据；
- 批量 `set` + `track.add` + `key.insert`，key 排序、Vector3 值与 undo/redo；
- `key.update` 改值与 transition、`key.remove` 删关键帧，undo/redo 恢复；
- create（scale 轨道、length、pingpong）与 undo/redo；
- delete 与 undo；
- 新建 `extra/slide` 库、undo 移除库、redo 恢复；
- rotation / method / bezier 三类轨道与关键帧；
- save-as 后重开，`run` 与 `move` 都在；
- 无库 AnimationPlayer 的默认库 create/undo/redo；
- 错误码：非 AnimationPlayer `invalid_params`、缺动画 `not_found`、bad base_version `conflict`、坏 track index `not_found`、坏 track type `invalid_params`；
- 返回节点路径是 `/root/Main/AnimationPlayer` 逻辑路径，不是编辑器内部 `@EditorNode@...` 路径。

结果：**66 PASS / 0 FAIL**（`%TEMP%\g14-animation-9.out`）。G14 时无引擎门 `tools/check.py`：30 工具 / 12 能力位 / 21 Python 文件，OK；`tools/gen-tool-specs.py --check` OK。

同构建回归（均 0 失败）：G1 83、G2 103、G3 187、G3b 102、G4、G5、G6、G7、G8 50、G9 43、G10 52、G11 44、G12 20、G13 14、C6 三档 3/3。加工具后同步了 G1/G2/G3 探针与 G11 的固定工具数断言，不是放宽行为断言。

发布包：`tools/package.py --with-exe` 生成 `dist/godot-agent-v2-<commit>.zip`（约 74.95 MB）；`--check --with-exe` 11 项 PASS；包内 G14 66、G13 14、G12 20、G11 44、G10/G9/G8/G7 均复跑通过。

## 5. 边界与未验证

- 没有播放动作：不能 play/seek/stop/queue/blend，也不能验证“播放中编辑”的当前位置是否保持；
- 替换 `Animation` 资源可能影响正在播放的 current animation；测试只覆盖停止状态；
- audio 轨道可以创建，key 插入不支持；
- 没有 1000+ 关键帧、超大轨道、长会话内存/性能测试；
- 只支持单个 `AnimationPlayer`，没有 AnimationTree/状态机、混合空间或 RootMotion 工具；
- 单客户端、editor-only 边界沿用 G13，不支持游戏进程里的动画编辑。

## 6. 下一步

如果继续 animation 域，优先做**试播闭环**（`animation.playback` 或扩展 `animation.mutate` 的 `preview`），并补“播放中编辑”的保持语义；其次是 AnimationTree/状态机。不要把 G14 说成完整覆盖 v1 的 animation 域。
