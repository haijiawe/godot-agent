# G27 animation audio track keys

> 状态：**完成**。不新增工具，扩展 `animation.query` / `animation.mutate` 支持 audio 轨道与关键帧；真机 `tests/g27_animation_audio.py` **36 passed / 0 failed**（`%TEMP%\g27-test-4.out`）。G14 同构建回归 **66/0**（`%TEMP%\g27-g14.out`）。
>
> 构建：`%TEMP%\g27-build-2.log`，VS 2026 / MSVC 14.52 / Windows SDK 10.0.26100.0，`scons: done building targets`，耗时 22.10 s（增量，仅 `animation_tools.cpp` 重编译与链接）。

## 1. 范围

G27 只补 **`animation` 域的 audio 轨道关键帧**，不新增产品工具：

- `animation.mutate` 的 `track.add` 支持 `type="audio"`，允许省略或空 `path`；
- `track.add` / `track.update` 支持 `use_blend`，仅 audio 轨道；
- `key.insert` / `key.update` 支持 audio key 的 `stream`、`start_offset`、`end_offset`；
- `animation.query` 对 audio 轨道返回 `use_blend`，audio key 返回结构化 `stream` 路径、`stream_type` 与 offsets；
- 继续复用现有整批 `UndoRedo`、`dry_run`、`base_version`、保存重开与错误码。

不做：音频播放控制、实时 DSP、音频导入设置、audio stream 资源创建/删除、播放中编辑保持、嵌套/组状态机。

## 2. 契约

### 2.1 轨道

`animation.mutate` 的 `track.add`：

```json
{"op": "track.add", "type": "audio", "use_blend": false, "keys": [
  {"time": 0.2, "stream": "res://tone.tres", "start_offset": 0.05, "end_offset": 0.3}
]}
```

- `type="audio"` 时 `path` 可省略或为空；其他轨道类型仍要求非空 `path`；
- `use_blend` 只允许 audio 轨道，省略时保持 Godot 默认值（`true`）；
- `track.update` 对 audio 轨道可把 `path` 设为空，非 audio 轨道仍拒绝空 path；
- `track.update` 的 `use_blend` 同样只允许 audio。

### 2.2 关键帧

audio key 的 `value` 形状：

```json
{"stream": "res://tone.tres", "start_offset": 0.05, "end_offset": 0.3}
```

- `stream` 必填，必须是 `res://` 或 `user://` 路径，且 `ResourceLoader` 能加载为 `AudioStream`；
- `start_offset` / `end_offset` 可选，默认 0；必须是非负数；`end_offset > 0` 时必须 `>= start_offset`；
- `key.insert` 可直接把上述字段放在 key 对象顶层；`key.update` 放在 `value` 对象里（也接受顶层字段）；
- `transition` / `time` 仍是通用 key 字段，audio 轨道上 `transition` 没有实际播放语义。

### 2.3 查询

`animation.query` 对 audio 轨道返回：

```json
{
  "type": "audio",
  "path": "",
  "use_blend": false,
  "key_count": 1,
  "keys": [{
    "time": 0.2,
    "transition": 1.0,
    "value": {
      "stream": "res://tone.tres",
      "stream_type": "AudioStreamGenerator",
      "start_offset": 0.05,
      "end_offset": 0.3
    }
  }]
}
```

- `stream` 返回资源路径；资源没有路径时返回空字符串，`stream_type` 仍返回类名；
- `json_safe()` 不再把 audio key 的 `stream` 对象压成 `{type,path}`，而是走专用 `audio_key_json()`。

### 2.4 错误

统一走 `invalid_params`，`data.reason` 说明具体原因：

- `audio stream was not found: <path>`；
- `audio stream could not be loaded: <path>`；
- `resource is not an AudioStream: <path>`；
- `audio start_offset must be a non-negative number`；
- `audio end_offset must be a non-negative number`；
- `audio end_offset must be zero or greater than start_offset`；
- `audio keys require a stream path string`；
- 非 audio 轨道使用 `use_blend`：`use_blend is only valid for audio tracks`。

## 3. 实现

改动集中在 `engine/modules/agent/animation/animation_tools.cpp`：

| 位置 | 改动 |
|---|---|
| 头文件 | 新增 `scene/resources/audio/audio_stream.h` |
| `load_audio_stream()` | 校验 `res://`/`user://`、`ResourceLoader::exists/load`、`Object::cast_to<AudioStream>` |
| `audio_key_json()` | audio key 查询专用结构，保留 `stream` 路径与 `stream_type` |
| `make_key_value()` | `TYPE_AUDIO` 从拒绝改为生成 `{stream, start_offset, end_offset}`；支持 `key.update` 的 `value` 包 |
| `track.add` | audio 允许空 path；`use_blend` 仅 audio |
| `track.update` | audio 允许空 path；`use_blend` 仅 audio |
| `track_summary()` | audio 轨道增加 `use_blend` |
| `track_summary()` 的 key | audio key 走 `audio_key_json()` |

未改 `animation_tools.h`、`specs/tools/animation.toml` 或 `register_tools.cpp`：工具数仍为 52，参数 schema 不变，变化在 `operations` 的内部对象与查询返回结构。

## 4. 证据

夹具复用 `tests/fixtures/g14-project`，测试在临时目录写入两个 `AudioStreamGenerator` `.tres`（`tone.tres` / `tone2.tres`）与一个普通 `Resource` `.tres`，不向仓库增加二进制音频。

`tests/g27_animation_audio.py` 覆盖：

1. audio 轨道 `track.add`（空 path、显式 `use_blend=false`）与单 action undo；
2. 查询轨道类型、空 path、`use_blend`、key 时间、stream 路径/类型、start/end offsets；
3. `track.update use_blend=true` 与回读；
4. `key.insert` 第二个 audio key（不同 stream 与 offsets）；
5. `key.update` 通过 `value` 包替换 stream 与 offsets；
6. key undo/redo 恢复 stream 与 offsets；
7. `scene.save` 后重开，audio 轨道、`use_blend`、stream 路径与 offsets 保持；
8. 缺失 stream、非 AudioStream、负 start、end < start 的错误码与 reason；
9. 非 audio 轨道使用 `use_blend` 的错误；
10. audio 轨道删除与 undo 恢复。

结果：

- G27：**36 passed / 0 failed**，`%TEMP%\g27-test-4.out`；
- G14：**66 passed / 0 failed**，`%TEMP%\g27-g14.out`；
- 构建：`%TEMP%\g27-build-2.log`，增量 22.10 s。

## 5. 边界与未验证

- 只测 `AudioStreamGenerator` 的 `.tres`；未测 `.ogg` / `.wav` 的导入资源、导入设置、循环点与 `AudioStreamInteractive`；
- `use_blend` 的默认值来自 Godot（audio 轨道默认 `true`）；测试显式写 `false` 再改 `true`，没有单独断言“省略时一定是 true”；
- audio key 的 `transition` 可写但无播放语义，未做拒绝；
- `key.update` 同时改 `stream` 和 `time` 时先写值再写时间，若时间排在 key 列表其他位置，索引会按 Godot 的排序变化；测试只改 value 与 offsets；
- 未覆盖播放中的 audio 轨道编辑保持、实时 DSP；效果器链重排已由 G29 补上（见 `docs/34`）；
- 未做 audio stream 的资源创建、删除、导入或缓存失效；
- `ResourceLoader` 对未导入的 `.ogg`/`.wav` 可能返回空；当前实现会报 `could not be loaded`，没有自动触发导入。
