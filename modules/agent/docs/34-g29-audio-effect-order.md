# G29 音频效果器链重排

> 目标：补上 G24 留下的“效果器链重排”缺口，不新增工具、不扩大工具面。
> 结论：`audio.mutate` 新增 `effect.move`，在影子模型上校验后对 live `AudioServer` 执行 remove + add，保留效果器 `enabled` 状态；G29 真机 27 项 0 失败。

## 1. 契约

`audio.mutate` 的 operation 从 6 个变为 7 个：

```text
bus.set / bus.create / bus.delete
effect.add / effect.remove / effect.set / effect.move
```

`effect.move` 字段：

| 字段 | 类型 | 必填 | 说明 |
|---|---|---|---|
| `bus` | string | 是 | 总线名，必须存在 |
| `effect` | int | 是 | 源效果器下标，`0..effect_count-1` |
| `to` | int | 是 | 目标下标，`0..effect_count-1`，语义是“移除后的最终位置” |

规则：

- `to == effect` 是 no-op，返回 `changed=false`；
- 单条 `effect.move` 的 `changed` 只由是否真的移动决定；整批仍按原规则汇总；
- 整批先在影子模型上按顺序执行，任一 operation 失败整批不写 live `AudioServer`；
- `dry_run` 只移动影子模型，不改真实效果器顺序，也不改 `enabled`；
- 运行态音频改动不进 `UndoRedo`，返回 `undo_recorded=false`；
- 生效后 `audio.query` 的 `effects[]` 顺序立即反映新链；
- 被移动效果器的 `enabled` 状态保持不变，未移动的效果器状态也不变。

`to` 是最终位置，不是“插入到某个元素之前”。例：`[A, B, C]` 执行 `effect=0, to=2` 得到 `[B, C, A]`；执行 `effect=2, to=0` 得到 `[C, A, B]`。

## 2. 实现

| 文件 | 改动 |
|---|---|
| `engine/modules/agent/audio/audio_tools.cpp` | `effect.move` 进入允许列表；影子模型重排；live `AudioServer` 重排 |
| `tests/g29_audio_effect_order.py` | 27 项真机驱动 |
| `docs/02-functional-spec.md` | 6.9 契约与证据行 |
| `docs/14-v1-v2-compare.md` | 音频缺口改为“实时 DSP、逐 send 增益” |

影子模型侧：

```cpp
const AudioEffectState moved = target.effects[effect_index];
target.effects.remove_at(effect_index);
target.effects.insert(to_index, moved);
```

live 侧：

```cpp
const bool enabled = p_server->is_bus_effect_enabled(bus_index, effect_index);
Ref<AudioEffect> effect = p_server->get_bus_effect(bus_index, effect_index);
p_server->remove_bus_effect(bus_index, effect_index);
p_server->add_bus_effect(bus_index, effect, to_index);
p_server->set_bus_effect_enabled(bus_index, to_index, enabled);
```

`AudioServer` 没有 `move_bus_effect`，只能 remove + add。`remove_bus_effect` 会丢掉 `enabled`，所以先读 `is_bus_effect_enabled`，插入后 `set_bus_effect_enabled` 还原。`add_bus_effect` 的第三个参数是位置，传 `to_index` 即最终下标。

## 3. 真机证据

构建：`%TEMP%\g29-build-1.log`，增量 20.45 s，VS 2026 / MSVC 14.52 / Windows SDK 10.0.26100。

| 套件 | 结果 | 日志 |
|---|---|---|
| G29 效果器链重排 | 27 passed / 0 failed | `%TEMP%\g29-test-1.out` |
| G16 音频域回归 | 106 passed / 0 failed | `%TEMP%\g29-g16.out` |
| G28 音频播放回归 | 51 passed / 0 failed | `%TEMP%\g29-g28.out` |

G29 覆盖：

1. G29 时工具面仍是 53 个，没有因为重排新增低层工具；G32 后为 54 个，G34 后为 55 个；
2. Master 初始 0 个效果器，连续 `effect.add` Reverb/Delay/Chorus 后顺序正确；
3. `effect.set enabled=false` 后，`effect.move` 把该效果器移到链尾，`audio.query` 顺序正确且 `enabled=false` 保留；
4. 再移回链首，顺序与禁用状态都保留；
5. `to == effect` 返回 `changed=false`，顺序不变；
6. `to` 越上界/下界、`effect` 越界、未知总线、缺 `to`、`to` 非 int 全部被拒绝；
7. 被拒绝的移动不改顺序；
8. “合法 move + 非法 effect.add”整批被拒绝，移动没有发生；
9. dry-run 只改影子模型，真实顺序不变；
10. 最终效果器数量、顺序和禁用状态与断言一致。

## 4. 边界

- 本次只补“效果器链顺序”，没有实时 DSP 实例注入、逐 send 增益、效果器预设或旁链；
- `effect.move` 只改顺序，不改效果器参数、类型和对象身份；
- 效果器 `enabled` 保留依赖 `is_bus_effect_enabled`；如果未来上游移除该接口，需要改为在 `AudioEffect` 上读状态；
- 测试用真实 `AudioServer`，不需要编辑场景；无音频设备参与，Dummy 驱动即可；
- 没有验证真实播放中重排是否产生爆音；这是运行时行为，不是本轮契约；
- 没有把 `effect.move` 做成独立工具，保持“少量高层工具”的方向。
