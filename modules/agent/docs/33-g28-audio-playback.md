# G28 audio playback

> 状态：**完成**。新增 `audio.playback`（T2，editor-only），并给 `audio.query` 增加 `include_players`；真机 `tests/g28_audio_playback.py` **51 passed / 0 failed**（`%TEMP%\g28-test-3.out`）。G16 同构建 **106/0**、G1 **83/0**、G2 **103/0**、G3 **187/0**、G24 **79/0**。
>
> 构建：`%TEMP%\g28-build-3.log`，VS 2026 / MSVC 14.52 / Windows SDK 10.0.26100.0，`scons: done building targets`，增量 20.93 s。

## 1. 范围

G28 补 **音频播放控制** 与 **播放器快照**：

- `audio.query` 新增 `include_players: bool = false`；为 true 时返回编辑场景内所有 `AudioStreamPlayer` / `AudioStreamPlayer2D` / `AudioStreamPlayer3D` 的快照；
- 新增 `audio.playback`，一个 `action` 入口覆盖 `play` / `seek` / `stop`；
- `play` 可带 `position_ms` 从指定位置开始；
- `seek` 必须显式给 `position_ms`；
- 播放是编辑器运行时预览，不写 `UndoRedo`，不改 `scene_version`；
- 继续复用 `dry_run`、路径/类型/范围校验与结构化错误。

不做：实时 DSP 实例、效果器链重排、逐 send 增益、音频导入/导出、播放中场景编辑保持、游戏进程播放控制。

## 2. 契约

### 2.1 查询

```json
{"include_players": true}
```

返回新增：

```json
{
  "players_included": true,
  "player_count": 4,
  "players_truncated": false,
  "players": [{
    "node": "/root/Main/Music",
    "class": "AudioStreamPlayer",
    "stream": "res://tone.tres",
    "stream_type": "AudioStreamGenerator",
    "stream_length": 0.0,
    "playing": false,
    "paused": false,
    "position": 0.0,
    "position_ms": 0,
    "volume_db": -4.0,
    "pitch_scale": 1.25,
    "bus": "Master"
  }]
}
```

- 遍历编辑场景根节点下的三种播放器，最多 128 个；超出置 `players_truncated=true` 并给 warning；
- `stream` 返回资源路径，嵌入资源没有路径时为空字符串；`stream_type` 仍返回类名；
- `include_players` 默认 false，不改变原有查询返回结构；
- `include_players=true` 要求编辑器进程且已打开场景，否则 `precondition_failed`。

### 2.2 控制

```json
{"node": "/root/Main/Music", "action": "play", "position_ms": 400}
```

- `action` 必须是 `play` / `seek` / `stop`；
- `position_ms` 必须是 int，范围 0..86400000（24 小时）；
- `seek` 必须显式给 `position_ms`；`play` 省略时从 0 开始；
- `play` / `seek` 要求播放器已挂 `AudioStream`，否则 `precondition_failed`；
- 节点必须是三种播放器之一；不存在返回 `not_found`，类型不符返回 `invalid_params` 并带 `expected` / `got`；
- 成功返回动作后的快照、`action`、`applied=true`、`changed=true`、`requested_position_ms`、`undo_recorded=false`；
- `dry_run` 返回动作前快照与 `would_play` / `would_seek` / `would_stop`，不改变播放状态。

### 2.3 错误

- `node must be a logical node path string`；
- `node was not found in the edited scene`（`data.param="node"`）；
- `node is not an audio stream player`（`data.expected` / `data.got`）；
- `action must be play, seek or stop`（`data.allowed`）；
- `the audio player has no stream`（`data.fix`）；
- `position_ms must be an int` / `seek requires position_ms` / `position_ms is out of range`。

## 3. 实现

| 文件 | 改动 |
|---|---|
| `engine/modules/agent/audio/audio_playback.cpp` | 新增：场景节点解析、三种播放器分派、快照、`audio_collect_players()`、`tool_audio_playback()` |
| `engine/modules/agent/audio/audio_tools.h` | 声明 `tool_audio_playback` 与 `audio_collect_players` |
| `engine/modules/agent/audio/audio_tools.cpp` | `audio.query` 解析 `include_players` 并拼接 `players[]` |
| `specs/tools/audio.toml` | `audio.query` 增加 `include_players`；新增 `audio.playback` 契约 |
| `engine/modules/agent/register_tools.cpp` | 由 `tools/gen-tool-specs.py` 生成，工具数 52 → 53 |

`audio.playback` 只调用 `play/seek/stop/is_playing/get_playback_position` 等公开 API，不碰 `AudioServer` 混音线程；三种播放器用 `AudioPlayerRef` 分派，避免把 2D/3D 当成普通播放器。

## 4. 证据

夹具 `tests/fixtures/g28-project`：

- `g28_scene.tscn` 含 `Music`（AudioStreamPlayer）、`Ambience`（2D）、`Sfx`（3D）、`Silent`（无 stream）；
- `tone.tres` 是 `AudioStreamGenerator`，不向仓库增加二进制音频。

`tests/g28_audio_playback.py` 覆盖：

1. 工具数为 53，`audio.playback` 可见；
2. 打开场景后 `include_players=true` 返回 4 个播放器，节点/类/stream 路径/类型/长度/音量/音高/bus 回读；
3. 默认查询不带 `players`；
4. `play` 的 dry-run 标记 `would_play` 且不改 live 状态；
5. `play(position_ms=400)` / `seek(position_ms=100)` / `stop` 的状态转换与 `requested_position_ms` 回显；
6. 2D / 3D 播放器可播放与停止；
7. 播放不改变 `scene_version`；
8. 无 stream、缺失节点、非播放器节点、非法 action、负/超大位置、seek 缺位置、非 string node、非 int position 的错误码与字段；
9. 结束时所有播放器停止。

结果：

- G28：**51 passed / 0 failed**，`%TEMP%\g28-test-3.out`；
- G16：**106 passed / 0 failed**，`%TEMP%\g28-g16-3.out`；
- G1：**83 passed / 0 failed**，`%TEMP%\g28-g1-3.out`；
- G2：**103 passed / 0 failed**，`%TEMP%\g28-g2-3.out`；
- G3：**187 passed / 0 failed**，`%TEMP%\g28-g3-3.out`；
- G24：**79 passed / 0 failed**，`%TEMP%\g28-g24-3.out`；
- 构建：`%TEMP%\g28-build-3.log`，增量 20.93 s。

## 5. 边界与未验证

- **headless 下播放位置不推进**：G28 用 `AudioStreamGenerator` + Dummy 音频驱动，`play(position_ms=400)` 后 `position` 仍为 0；测试只断言 `playing`、`action` 与 `requested_position_ms`，没有断言真实混音位置。真实音频设备下的起播偏移仍未在本机验证。
- `AudioStreamGenerator::get_length()` 返回 0（生成器无固定长度），因此快照的 `stream_length` 在夹具上为 0；有长度的 `.wav` / `.ogg` 未覆盖。
- 未验证 `stream_paused` / `set_stream_paused`；快照只读 `paused`。
- 播放不进 `UndoRedo`，停止后不恢复播放前位置；这与 G22 动画播放的“预览”定位一致。
- 未覆盖实时 DSP 实例、逐 send 增益、音频导入设置与多进程播放器聚合；效果器链重排已由 G29 补上（见 `docs/34`）。
- 工具只对编辑场景根下的播放器生效；不遍历自动加载单例、其他打开场景或游戏进程。
