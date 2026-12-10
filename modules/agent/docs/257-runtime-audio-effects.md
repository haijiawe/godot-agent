# 257 — runtime.audio 效果器参数

## 目标

在不新增第 122 个工具的前提下，把 `runtime.audio` 从“总线音量/播放控制”扩展到“已有总线效果器的参数读写”。继续沿用原生 C++ 进程内工具层、dry-run 和岗位工具边界。

> 后续：[258](258-runtime-audio-management.md) 在此基础上加入总线/效果器增删移动、send、批量参数和峰值验证；本文的“边界”只描述 257 当时的范围。

## 接口

`runtime.audio` 的 `action` 从 `state | bus | play | stop` 扩展为：

- `state`：读取全部总线；每条总线新增 `effects` 摘要和 `effect_count`。
- `bus`：读取或修改总线；返回的 `state`/`before`/`after` 中同样带 `effects`。
- `effect`：读取或修改某条总线上已有的效果器。
- `play` / `stop`：保持原有播放器控制。

`effect` 参数：

| 参数 | 类型 | 说明 |
| --- | --- | --- |
| `bus` | string | 必填，总线名 |
| `effect` | int | 必填，效果器索引；从 `bus`/`state` 的 `effects[].index` 取得 |
| `parameter` | string | 可选，效果器属性名，例如 `wet`、`room_size` |
| `value` | string | 可选，写入值；按属性类型转换 |
| `enabled` | bool | 可选，启用/停用该效果器 |

调用形态：

1. 只带 `bus + effect`：返回效果器完整 `parameters` 列表。
2. 带 `parameter` 不带 `value`：只读一个参数，返回 `type`、`hint`、`hint_string`、`value`。
3. 带 `parameter + value`：写入一个参数；`dry_run=true` 时返回 `would_apply`、`before`、`after`，不改真实状态。
4. 带 `enabled`：启用/停用效果器；同样支持 dry-run。
5. `value` 不带 `parameter` 直接拒绝。

效果器摘要字段：

```json
{
  "index": 0,
  "class": "AudioEffectReverb",
  "name": "AudioEffectReverb",
  "enabled": true
}
```

完整参数项字段：

```json
{
  "name": "wet",
  "type": "float",
  "hint": 1,
  "hint_string": "0,1,0.01",
  "value": "0.4"
}
```

## 实现

- `engine/modules/agent/runtime/runtime_server.cpp`
  - 新增 `_audio_value_preview`：浮点值用 6 位小数并去掉尾零，避免 `0.40000000596046` 这类噪声；字符串超过 256 字符截断。
  - 新增 `_audio_effect_parameters`：遍历 `AudioEffect` 的 `get_property_list()`，只保留 `PROPERTY_USAGE_EDITOR` 且非只读的属性，过滤 `script` 与 `resource_*` 内置属性，最多 128 项。
  - 新增 `_audio_effect_summary` / `_audio_effect_state`：输出 `index/class/name/enabled` 和完整参数列表。
  - `_audio_bus_state` 增加 `effects` 与 `effect_count`。
  - `_handle_audio` 增加 `action=effect`：定位总线、校验效果器索引、读取/转换/写入属性；`Object::set()` 返回 `void`，写入后重新读取真实状态。
  - `value` 按属性类型转换：float 接受数值或数字字符串；int 接受整数/浮点/整数字符串；bool 接受 `true/false/1/0`；String、StringName 原样转换；其他类型返回 `invalid_params`。
- `engine/modules/agent/runtime/runtime_manager.cpp`
  - action 白名单加入 `effect`。
  - `effect` 要求 `bus` 和 `effect >= 0`。
  - 转发 `effect`、`parameter`、`value`、`enabled`。
- `specs/tools/runtime.toml`
  - action enum 加入 `effect`。
  - 新增可选参数 `effect`（默认 `-1`）、`parameter`、`value`、`enabled`，均不带空字符串默认值，避免“只查询”被工具层填成“写入空值”。
- `engine/modules/agent/register_tools.cpp` 由 `tools/gen-tool-specs.py` 重新生成，工具面仍 **121 工具 / 12 能力位**。

## 边界

- 只操作运行时已经存在的效果器；不新增/删除/重排效果器，不修改 bus layout。这些仍由 `audio.layout` 或项目资源负责。
- 一次只写一个参数；不提供批量参数表。
- 不支持 `Object`、`Array`、`Dictionary` 等复杂属性类型，遇到时返回 `invalid_params`。
- 属性名区分大小写，必须是 `parameters[].name` 中的原名。
- 写入使用 `AudioEffect` 资源的 `Object::set()`，测试验证了读回值；未做听感/频谱级验证。
- `action=effect` 属于 T3 写入口，真实写入需要 `confirm`；只读 `state` 不需要。

## 验收

- 构建：Windows editor，0 错误。
- `tools/check.py`：121 tools / 12 capabilities；23 岗位、57 包、snapshot OK；184 个 Python 文件语法 OK。
- `tests/g260_audio_effects.py`：21 / 0。覆盖 bus 效果器摘要、完整参数、单参数读、dry-run、写入读回、enable/disable、缺失效果器、缺失参数、坏浮点值、`value` 缺 `parameter`。
- `tests/g89_runtime_audio_animation.py`：29 / 0，原有 `state/bus/play/stop` 未回归。
- `tests/g76_tools.py`：167 / 0，全工具契约未回归。

证据：`docs/evidence/g260/audio-effects.txt`。
