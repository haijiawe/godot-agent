# 0002 — Engine 冻结时间缩放读回接口

先读 [README.md](README.md) 的三条要求；决策理由见 [adr/0008](../../adr/0008-engine-frozen-time-scale-getter.md)。

## 为什么必须改上游

`runtime.time.set` 的契约是"只改给了的旋钮，省略的保持原值"。判断"当前是否冻结"
需要读 `Engine::freeze_time_scale`，而它在 4.8 beta 里是 `protected` 成员，
只有 setter 没有 getter。`get_time_scale()` 冻结时返回 0，但用户把缩放主动设成
0 时也返回 0——两者混在一起，工具会在"已冻结"时把 `frozen` 报成 false，
下一次只传 `scale` 的调用会顺手解冻。

模块做不到：`Engine` 是 core 单例，`freeze_time_scale` 没有反射属性，模块也无法
从 `get_time_scale()` 反推（信息已经丢了）。

## 改了什么

`core/config/engine.h` +1 行（public 段声明）、`core/config/engine.cpp` +4 行
（返回成员，无副作用），共 5 行；基线 `4d0d43b77`，与补丁 0001 同基线。
打/退命令在补丁文件头。

## 上游修复后怎么撤

上游若加了同名 getter，直接删本 patch 与本文，ADR 0008 改"被上游取代"；
模块侧 `engine->is_frozen_time_scale()` 调用点不用动。若上游改成别的读法
（例如把 freeze 状态并进 `get_time_scale` 的返回值），模块侧要同步改一处调用。
