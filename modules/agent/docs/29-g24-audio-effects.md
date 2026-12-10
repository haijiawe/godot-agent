# G24 音频深度：效果器参数与总线 send

> 状态：**已完成并真机验收**。在 G16 的 `audio.query` / `audio.mutate` 上补效果器参数读写与总线 send 路由，**不新增工具、不新增能力位**；产品工具保持 **49 个 / 12 个能力位**。真机 `tests/g24_audio_effects.py` **79 项 0 失败**；同构建 G1/G2/G3/G16 回归全绿。本文记录契约、实现取舍、验收证据与边界。G25 后来新增 `animation.tree_query/tree`，产品工具增至 51；本文保留 G24 的 49 工具口径。

## 1. 为什么不是新工具

v1 的 `audio` 只有 9 个工具，本身没有“效果器参数、总线 send、播放控制”这三类能力；G16 已经覆盖 v1 的总线/效果器链/布局。G24 补的是 v2 自己在 `docs/14` 里列出的额外缺口，因此不照搬 v1 的工具名，也不为“设置一个参数”再开一个工具。

改动集中在两个已有入口：

| 入口 | G24 新增 |
|---|---|
| `audio.query` | `include_parameters`（默认 false）；效果器条目返回 `parameters` / `parameter_count` / `parameters_truncated` / `parameters_included` |
| `audio.mutate` | `bus.set` 支持 `send`；`effect.add` / `effect.set` 支持 `properties` 属性包 |

## 2. 契约

### 2.1 `audio.query`

```json
{
  "name": "audio.query",
  "arguments": {"include_effects": true, "include_parameters": true}
}
```

每个 effect 条目在原有 `index/type/enabled` 之外增加：

| 字段 | 含义 |
|---|---|
| `parameters_included` | 本次是否请求了参数 |
| `parameters` | 可编辑的 bool/int/float/string 参数名到当前值；最多 64 项 |
| `parameter_count` | `parameters` 的条目数 |
| `parameters_truncated` | 是否因 64 项上限被截断 |

`resource_path`、`resource_name`、`resource_local_to_scene`、`resource_scene_unique_id`、`script` 与只读/内部属性不会出现在 `parameters` 里。参数默认不返回，避免一次查询把整条效果器链的所有属性都塞进上下文。

### 2.2 `audio.mutate`

`bus.set` 新增：

```json
{"op": "bus.set", "bus": "SFX", "send": "Music"}
```

`effect.add` / `effect.set` 新增：

```json
{"op": "effect.add", "bus": "Music", "type": "AudioEffectReverb",
 "properties": {"room_size": 0.7, "wet": 0.4}}
```

`effect.set` 可以只给 `properties`，也可以和 `enabled` 同时给；两者至少要有一个。`properties` 必须是非空对象，键必须是目标效果器类真实存在且可写的参数。

参数类型按 `PropertyInfo` 收敛：

| 属性类型 | 接受值 | 说明 |
|---|---|---|
| bool | bool | 原样 |
| int | int，或值为整数的数字 | 拒绝小数、NaN/Inf、INT32 越界 |
| float | int/float | 拒绝 NaN/Inf |
| string / StringName | string | 最长 256 字符 |

`PROPERTY_HINT_RANGE` 的 `min,max` 会被校验；带 `or_less` / `or_greater` 的边界不强制。越界返回 `invalid_params`，并带 `min` / `max`。未知参数返回 `invalid_params`，并带 `param=properties.<name>`、`available` 参数名列表与 `operation_index`。

### 2.3 send 规则

- 目标总线必须存在；不存在回 `not_found` + `available`。
- 普通总线不能 send 到自己；Master 的 send 只能是 Master（或保持原值）。
- 不能形成反馈环：若目标总线的 send 链最终回到当前总线，回 `invalid_params`，消息含 `feedback cycle`。
- 删除一个仍被其它总线当作 send 目标的总线，回 `conflict` + `senders`；先把 send 改到别处再删。
- 新建总线默认 send 到 Master，并由 `AudioServer::set_bus_send` 回读确认。

## 3. 实现与安全

`engine/modules/agent/audio/audio_tools.cpp`：

1. **影子模型**：`AudioBusState` 增加 `send`，`AudioEffectState` 增加 `parameters`。`capture_buses()` 把真实 `AudioServer` 总线、效果器开关和可编辑参数读进模型。
2. **整批校验**：所有 `operations` 先在模型上跑完；任何一条失败都不会碰真实 `AudioServer`，也不会留下半条总线或半个效果器。
3. **应用与回滚**：校验通过后先 `generate_bus_layout()` 快照；应用阶段逐条写真实 server，写 send 后回读 `get_bus_send`，写效果器参数后回读对象属性；任一步失败用 `set_bus_layout(snapshot)` 回滚，并回 `rolled_back=true`。
4. **dry_run**：在模型阶段返回 `would_apply=true`、`changed`、`bus_count`、`effect_count`，不分配真实效果器、不改 send、不写布局。
5. **参数写入不信任原始 JSON 数值类型**：外部 JSON 会把整数解析成数字，应用阶段按目标 `PropertyInfo` 把 int 收敛为 float（反之亦然），再回读确认，避免 `expected 40, got 40.0` 这类类型假失败。
6. **不新增 UndoRedo**：音频总线是进程状态，不是场景节点；G16 的 `undo_recorded=false` 语义保持不变。布局文件仍通过 `audio.layout` 的确认门落盘。

## 4. 真机验收

驱动：`tests/g24_audio_effects.py`，夹具 `tests/fixtures/g16-project` 复制到临时目录。

覆盖：

- `include_parameters` 开/关、Reverb 与 Chorus 的参数读取、`parameter_count` / `parameters_truncated`。
- `effect.add` 创建时带参数、`effect.set` 部分参数更新、`enabled` 与 `properties` 同时更新、no-op。
- 未知参数、空 properties、越界、错误类型、只读属性、`or_less` 边界。
- `bus.set send`、自 send、Master 非 Master send、反馈环、未知目标、删除被 send 的总线、改 send 后删除。
- 失败批次不建总线/不增效果器、dry_run 不改真实状态。
- 布局保存/加载后效果器参数与 send 恢复。

结果：**79 passed / 0 failed**，日志 `%TEMP%\g24d-audio.out`，构建 `%TEMP%\g24-build-8.log`。

同构建回归：

| 套件 | 结果 | 日志 |
|---|---|---|
| G1 | 83 PASS / 0 | `%TEMP%\g24d-g1_smoke.out` |
| G2 | 103 PASS / 0 | `%TEMP%\g24d-g2_smoke.out` |
| G3 | 187 PASS / 0 | `%TEMP%\g24d-g3_smoke.out` |
| G16 | 106 PASS / 0 | `%TEMP%\g24d-g16_audio.out` |
| G24 | 79 PASS / 0 | `%TEMP%\g24d-audio.out` |

无引擎校验：`python tools/check.py` → `tool-contracts: OK (49 tools, 12 capabilities)`、`python syntax: OK (31 files)`、`checks: OK`。

## 5. 明确不做

- **不做播放控制**：`AudioStreamPlayer.play/stop`、position、pitch 属于运行时/场景节点；v1 的 9 个音频工具也没有这类能力，G24 不把节点播放混进总线工具。
- **不做实时 DSP 实例参数**：只改 `AudioEffect` 资源属性，不直接操作 `AudioEffectInstance` 的内部 DSP 状态；参数在下次效果器实例更新时生效。
- **不做效果器链重排/替换**：G24 时仍只支持 `effect.add/remove/set`，不新增 `move`；该缺口已由 G29 的 `effect.move` 补上（见 `docs/34`）。
- **不做 send 增益/独立发送量**：Godot 的 `AudioServer` 只有 `set_bus_send` 路由，没有逐 send 的 gain；需要音量请在目标总线上调 `volume_db`。
- **不做 audio 轨道 key**：动画资源里的 audio 轨道关键帧仍属于 `animation.mutate` 的后续缺口。
