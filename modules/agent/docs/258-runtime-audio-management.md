# 258 — runtime.audio 总线与效果器管理

## 目标

在不新增第 122 个工具的前提下，把 `runtime.audio` 从“已有总线/效果器的参数读写”继续扩展到运行时音频图编辑：

- 新增、删除、重排效果器；
- 新建、删除、移动总线，建立/断开 send；
- 一次写入多个混合类型参数；
- 用真实音频峰值下降/恢复验证效果器链确实影响输出。

仍沿用原生 C++ 进程内工具层、dry-run、T3 确认门和岗位工具边界。工具面保持 **121 工具 / 12 能力位 / 23 岗位 / 57 包**。

## 接口

`runtime.audio` 的 `action` 仍为 `state | bus | effect | play | stop`，通过操作子字段区分读写。

### 总线

`action=bus` 的 `bus_op`：

| 值 | 必填 | 行为 |
| --- | --- | --- |
| `set` | `bus` | 修改 `volume_db`、`mute`、`solo`、`bypass`、`send`；原有行为 |
| `create` | `bus` | 新建总线；`to` 为插入位置，`-1` 表示追加；可同时给 `send`、`volume_db`、`mute`、`solo`、`bypass` |
| `remove` | `bus` | 删除总线；拒绝 Master，拒绝仍被其他总线作为 send 目标的总线 |
| `move` | `bus` + `to` | 移动总线；拒绝 Master |

`send` 会校验目标总线存在、非空，并拒绝自环和跨总线环路。总线状态新增：

```json
{
  "name": "SFX",
  "volume_db": 0.0,
  "mute": false,
  "solo": false,
  "bypass": false,
  "effect_count": 1,
  "effects": [{ "index": 0, "class": "AudioEffectReverb", "enabled": true }],
  "peak_left_db": -18.2,
  "peak_right_db": -18.2,
  "peak_db": -18.2
}
```

`peak_*` 来自 `AudioServer` 的总线峰值表；总线没有通道或读不到时返回 `-200` dB 作为静音底。

### 效果器

`action=effect` 的 `effect_op`：

| 值 | 必填 | 行为 |
| --- | --- | --- |
| `set` | `bus` + `effect` | 原有参数读写、enable/disable |
| `add` | `bus` + `effect_class` | 按类名实例化并插入；`at_position` 为插入位置，`-1` 表示追加 |
| `remove` | `bus` + `effect` | 删除效果器 |
| `move` | `bus` + `effect` + `to` | 移动效果器，保留原 `enabled` |

`add` 支持 `parameters` 批量参数和 `enabled`。dry-run 会实例化一个临时 `AudioEffect`、应用参数并生成 `after.parameters` 预览，但不会加入总线。

`move` 的响应带移动后的 `effects` 列表，便于确认顺序。

### 批量参数

`parameters` 是对象，键为效果器属性名，值为要写入的值。它与旧的 `parameter + value` 互斥，同时出现返回 `invalid_params`。

批量写入顺序：

1. 逐个查找属性并做类型转换；
2. 全部转换通过后写入；
3. 写入后逐个读回比较；
4. 任一项失败，回滚已写入字段并返回 `invalid_params`。

支持 `float`、`int`、`bool`、`String`、`StringName`；其他类型要求传入 Variant 与属性类型完全一致（当前内置 `AudioEffect` 没有可实测的 Array/Dictionary 属性）。

`PROPERTY_HINT_ENUM` 的 INT 属性按**枚举序号**写入，不按显示值。例如 `AudioEffectPitchShift.fft_size` 的 `1024` 对应序号 `2`。

## 实现

- `engine/modules/agent/runtime/runtime_server.cpp`
  - `_handle_audio` 增加 `bus_op` 与 `effect_op` 分支。
  - `_audio_bus_names`、`_audio_send_would_cycle`、`_audio_apply_bus_fields`：总线创建/删除/移动和 send 校验。
  - `_audio_bus_state` 增加 `effects/effect_count` 与 `peak_*`。
  - `_audio_effect_parameters`、`_audio_effect_summary`、`_audio_effect_state`：效果器列表与完整参数。
  - `_find_audio_effect_parameter`、`_coerce_audio_effect_value`、`_audio_effect_value_matches`、`_apply_audio_effect_parameters`：批量转换、写入、读回与回滚。
  - `_audio_effect_value_matches` 对 INT/FLOAT 做跨类型数值比较，兼容属性元数据声明为 FLOAT、setter 实际收 int 的效果器（如 `AudioEffectPitchShift.oversampling`）。
- `engine/modules/agent/runtime/runtime_manager.cpp`
  - 转发 `bus_op`、`effect_op`、`effect_class`、`at_position`、`to`、`parameters`、`send`。
  - `bus_op` 只在 `action=bus` 生效；`effect_op` 只在 `action=effect` 生效。
  - `effect_op=add` 不要求 `effect`，其他 `effect_op` 要求 `effect >= 0`。
  - `parameters` 必须是 Dictionary；`send` 非空。
- `specs/tools/runtime.toml`
  - 新增 `bus_op`（默认 `set`）、`effect_op`（默认 `set`）、`effect_class`、`at_position`（默认 `-1`）、`to`（默认 `-1`）、`parameters`（object）、`send`。
  - `at_position`/`to` 的 `-1` 是“追加/未指定”哨兵，工具层原样转发，游戏端只在 `>= 0` 时视为显式位置。
- `engine/modules/agent/register_tools.cpp` 由 `tools/gen-tool-specs.py` 重新生成，工具数仍 121。

## 边界

- 只编辑运行时 `AudioServer` 的总线和效果器，不写回项目资源；持久化仍走 `audio.layout action=save` 或场景/资源工具。
- `remove` 总线不做级联重路由；仍被 send 引用的总线会被拒绝，需要先清 send。
- `add` 只接受 `AudioEffect` 子类；非法类名、越界位置、非法参数返回结构化错误。
- 效果器属性名区分大小写。
- 峰值验证是客观电平，不是人工听感或频谱分析；它证明效果器链改变了输出电平，不证明听感符合预期。
- 所有 `bus`/`effect` 写操作属于 T3，真实写入需要 `confirm`；`action=state` 只读不需要。

## 验收

- 构建：Windows editor，0 错误。
- `tools/check.py`：121 tools / 12 capabilities；23 岗位、121 可达、57 包（51 shared / 6 exclusive）；snapshot OK；185 个 Python 文件语法 OK。
- `tests/g261_audio_management.py`：**53 / 0**。覆盖：
  - 批量参数 dry-run 预览与不落盘；
  - `effect add` 的类名、插入位置、参数预览、真实添加；
  - `effect move/remove` 的 dry-run 与真实顺序/数量；
  - 真实音频峰值：440Hz 音源 → `SFX` 峰值可见 → 加 `AudioEffectAmplify(-80dB)` 后下降 >15dB → 移除后恢复 >15dB；
  - float + StringName（Compressor）与 int + float（PitchShift）混合批量写；
  - 总线 `create/move/send/remove`、Master 保护、非法类名、非法批量参数、`parameter` 与 `parameters` 互斥。
- `tests/g260_audio_effects.py`：21 / 0，原有参数层未回归。
- `tests/g89_runtime_audio_animation.py`：29 / 0，原有 `state/bus/play/stop` 未回归。
- `tests/g76_tools.py`：167 / 0，全工具契约未回归。

证据：`docs/evidence/g261/audio-management.txt`。
