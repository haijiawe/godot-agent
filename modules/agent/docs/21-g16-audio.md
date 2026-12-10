# 21 · G16 高层音频总线与效果器

> 后续变化：G24 已在同一组工具上补 `audio.query include_parameters`、`bus.set send` 与 `effect.add/effect.set properties`，当前计数仍为 49 个工具；最新证据见 [29-g24-audio-effects.md](29-g24-audio-effects.md)。本文保留 G16 收口时的 106 项证据口径。

> 范围：`audio.query` / `audio.mutate` / `audio.layout` 三个产品工具。
> 目标不是复刻 v1 的 9 个低层音频工具，而是“一次查全、一次改一批、布局单独确认”。

## 1. 为什么是三个工具

v1 的音频面是 9 个单步工具：`audio.bus.list/set/create/delete`、`audio.effect.add/remove/set`、`audio.layout.save/load`。  
v2 若照搬，模型做一次“建 Music 总线 + 设音量 + 挂混响”需要 5 次往返，且每次都可能留下半成品状态。

G16 把运行态总线与效果器合并成批量模型：

| 工具 | 能力位 / 分级 | 作用 |
|---|---|---|
| `audio.query` | `runtime.read` / T1 | 读总线表、效果器链、默认布局路径 |
| `audio.mutate` | `scene.write` / T2 / dry_run | 批量建/删总线、设音量/静音/独奏/旁路、加/删/开关效果器 |
| `audio.layout` | `resource.write` / T2 / dry_run / 确认门 / editor-only | 保存或加载 `AudioBusLayout` 文件；可选写入项目默认布局 |

`audio.mutate` 不声明 `undo=true`：`AudioServer` 的总线与效果器不属于 `UndoRedo` 栈。整批写入先在一份影子模型上按顺序校验，再落到 `AudioServer`；真写前用 `generate_bus_layout()` 取快照，中途失败用 `set_bus_layout(snapshot)` 回滚。`dry_run` 只改影子模型，不碰 live 状态。

## 2. 契约

### 2.1 `audio.query`

参数：

- `include_effects`：默认 true；false 时只返回 `effect_count`，不返回 `effects[]`。

返回：

- `bus_count`、`buses[]`、`default_layout`；
- 每条总线：`index`、`name`、`volume_db`、`mute`、`solo`、`bypass`、`send`、`effect_count`、`effects_included`；
- `include_effects=true` 时每条总线还有 `effects[]`（`index`、`type`、`enabled`）与 `effects_truncated`；
- 超过 256 个效果器时截断并返回 `warnings`；
- 进程没有 `AudioServer` 时返回 `unsupported`。

### 2.2 `audio.mutate`

参数：

- `operations`：必填，1..64 条。

operation：

| op | 字段 | 说明 |
|---|---|---|
| `bus.set` | `bus`，可选 `volume_db` / `mute` / `solo` / `bypass` | 至少给一个字段；`volume_db` 范围 -80..24 |
| `bus.create` | `name` | 1..64 字符且唯一；追加到末尾；总线总数上限 255 |
| `bus.delete` | `bus` | 拒绝 `Master`（index 0）；不能删到 0 条 |
| `effect.add` | `bus`、`type`，可选 `enabled` | `type` 必须可实例化且继承 `AudioEffect`；每条总线最多 256 个 |
| `effect.remove` | `bus`、`effect` | `effect` 是当前链下标 |
| `effect.set` | `bus`、`effect`、`enabled` | 只切换启用状态 |

约束：

- 整批先在影子模型上按顺序应用，任一条失败整批不落盘；
- 同一批后面的 operation 能看到前面的模型变化（例如先 create 再 set）；
- `dry_run` 返回 `would_apply=true`、`changed`、`bus_count`、`buses`、`effect_count`，不写 live 状态；
- 真写返回 `applied=true`、`changed`、最终总线/效果器计数，`undo_recorded=false`；
- 失败数据带 `operation_index`、`op`，按需带 `param` / `expected` / `got` / `fix`；未知总线还带 `available[]`。

### 2.3 `audio.layout`

参数：

- `action`：`save` 或 `load`；
- `path`：必须位于 `res://` / `user://` 沙箱内，且以 `.tres` / `.res` 结尾；
- `overwrite`：默认 false；目标存在时 save 需显式 true；
- `set_default`：默认 false；save 时同时写 `ProjectSettings` 的 `audio/buses/default_bus_layout` 并保存 `project.godot`。

`save`：

- `dry_run` 返回 `would_save` / `would_set_default`，不写文件；
- 真写用 `generate_bus_layout()` + `ResourceSaver::save`；
- 返回 `path`、`bus_count`、`buses`、`bytes`、`saved`、`default_updated`、`default_layout`；
- `set_default` 写项目设置失败时恢复旧值并返回失败，不谎报成功。

`load`：

- 文件必须存在且能被 `ResourceLoader` 读成 `AudioBusLayout`；
- `dry_run` 返回 `would_load` 与当前 `current_buses`，不替换总线；
- 真写调用 `AudioServer::set_bus_layout`，返回 `loaded=true` 与加载后的 `buses`；
- 该工具会替换整个运行时总线表，因此 `requires_confirmation=true`；未确认直接返回 `confirmation_required`。

`audio.layout` 是 `editor_only`：游戏进程不暴露写项目文件的入口。

## 3. 计数影响

G16 后产品工具 **37 个 / 12 个能力位**。域分布新增 `audio 3`：

| 探针 | G15 | G16 |
|---|---|---|
| G1 默认 / 只读 / 写档 / 危险 | 36 / 16 / 28 / 36 | 39 / 17 / 31 / 39 |
| G2 `product_tool_count` | 34 | 37 |
| G3 编辑器写档 / 只读 / 危险 | 27 / 16 / 27 | 30 / 17 / 30 |
| G11 `tools.list` | 34 | 37 |
| C6 游戏模式只读 / 写档 / 危险 | 10 / 13 / 20 | 11 / 15 / 22 |

C6 里 `audio.query` 在只读档可见，`audio.mutate` 在写档可见；`audio.layout` 因 `editor_only` 在游戏进程隐藏。

## 4. 验证

真机命令：

```powershell
python tests/g16_audio.py --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe
```

结果：**106 PASS / 0 FAIL**，日志 `%TEMP%\g16-audio-2.out`。  
构建：`%TEMP%\g16-build-3.log`，`BUILD_EXIT=0`，34.70 s。

覆盖：

- `tools/list` 37 个产品工具，三个 audio 工具可见；
- 初始 Master 总线、`include_effects=false`、默认布局查询；
- `dry_run` 预览总线且不改变 live 状态；
- 批量 create → set → effect.add → effect.set → remove → delete 的顺序语义；
- 无操作 batch 的 `changed=false`；
- 未知总线、重复总线、删 Master、空 operations、65 条 operations、未知 op、`bus.set` 缺字段、音量越界、超长总线名、非法效果器类型、效果器下标越界、`effect.set` 缺 enabled、非对象 operation、同批重复 create；
- 批量后段非法时前段 create 不残留（影子模型原子校验）；
- `audio.layout` dry save 不写文件、未确认 save 返回确认门、确认后文件存在；
- 改运行态后 load 恢复总线、音量与效果器；未确认 load 保持原状；
- `set_default` 写 `project.godot` 的 `[audio] buses/default_bus_layout`，`audio.query` 能读回；
- 扩展名错误、文件不存在、非 `AudioBusLayout` 资源、未知 action、路径逃逸。

同一构建的回归：

| 套件 | 结果 |
|---|---|
| G1 真机 | 83 PASS / 0 FAIL |
| G2 | 103 PASS / 0 FAIL |
| G3a | 187 PASS / 0 FAIL |
| G11 | 44 PASS / 0 FAIL |
| C6 三档 | 3/3（11 / 15 / 22） |

`tools/check.py` 与 `tools/gen-tool-specs.py --check` 均为 37 tools / 12 capabilities。

## 5. 发布包验证

- 最终提交：`ea7f3b18eb9137d333734fda090db8a81ffc5009`（G16 功能提交 `f0e235a` + G15 计数同步 `ea7f3b1`）。
- 包：`dist/godot-agent-v2-ea7f3b18eb91.zip`，75,068,189 bytes，SHA-256 `B7D1EE080F67F6769D2EC6F1D978D73A64EF11ECA24E3B82FF2177099A1755E9`。
- `python tools/package.py --check --with-exe` 11 项 PASS：必需文件、commit、37 工具、zip 可读、单根目录、manifest、包内 README、无绝对路径、无仓库状态、大小、引擎二进制。
- 包内二进制复跑：G16 106 PASS / 0 FAIL；G15 113 PASS / 0 FAIL（先修正 G15 测试硬编码的 34 工具为 37）；G14 66 PASS / 0 FAIL。

## 6. 已知边界

- 只覆盖总线与效果器的“存在/开关/音量/静音/独奏/旁路”，不覆盖效果器参数（混响时间、EQ 频段等）与总线 send 路由。
- 不覆盖 `AudioStreamPlayer` 播放控制、音频文件导入、波形/频谱读取。
- 运行态总线改动没有 `UndoRedo`；回滚只保证单批失败时恢复到批前快照，不是跨调用历史。
- 回滚路径（快照 + `set_bus_layout`）已实现，但当前测试只触发了影子模型的原子拒绝，没有构造出“模型通过、真写中途失败”的确定性场景，因此该分支尚未被真机覆盖。
- `audio.query` 每条总线最多返回 256 个效果器；超过时截断并 warning。
- `audio.layout` 只接受 `.tres` / `.res`，不接受 `.tscn` 或任意二进制布局。
- `set_default` 会写 `project.godot`，测试使用临时项目副本；不要在真实项目里无确认调用。
