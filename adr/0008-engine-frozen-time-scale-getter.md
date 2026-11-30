# 0008. 用 5 行上游补丁补 `Engine::is_frozen_time_scale()`，不在模块侧猜冻结状态

- 状态：已采纳
- 日期：2026-11-29
- 影响面：`engine/patches/0002-engine-frozen-time-scale-getter.patch`、
  `core/config/engine.{h,cpp}`（上游）、`tools/builtin/runtime/runtime_tools.cpp` 的调用点；
  对应补丁 0002

## 背景

`runtime.time.set` 的契约是"只改调用方给了的旋钮"：只传 `frozen` 不能顺手重置
`scale`，只传 `scale` 也不能顺手解冻。这要求读回当前 freeze 状态。

Godot 4.8 beta（基线 `4d0d43b77`）的 `Engine` 只有 `set_freeze_time_scale(bool)`，
`freeze_time_scale` 是 `protected` 成员。`get_time_scale()` 在冻结时返回 0，
但"用户把缩放设成 0"同样返回 0——**两个状态在公开 API 上不可区分**。
`docs/16 §7.62` 已经把这个坑记成硬伤：冻结的真机判据只能是"elapsed 不变而
frame_count 继续涨"，那是外部观测，不是读状态。

## 决定

给上游加一个 5 行的只读 getter：`core/config/engine.h` 声明、`engine.cpp` 返回
`freeze_time_scale`。模块侧继续调用 `engine->is_frozen_time_scale()`，不引入
"模块自己记一份冻结状态"的影子状态。

## 理由

**否决 A：模块侧用 `get_time_scale()==0 && get_unfrozen_time_scale()!=0` 反推。**
这是唯一看起来不用改上游的方案，但它在"用户先把 `scale` 设成 0、再冻结"时
把已冻结报成未冻结，随后一次只传 `scale` 的调用会把它解冻——错误恰好出在工具
自己造得出来的状态上，测试还很难覆盖。

**否决 B：模块维护一个 `frozen_override` 影子变量。** 引擎可能在别处
（脚本、编辑器）调 `set_freeze_time_scale`，影子变量立刻与真实状态分叉；
再叠上撤销/重载场景，分叉不可收敛。

**否决 C：把 freeze 状态从 `runtime.state.get` 的契约里删掉。** 冻结是运行时
自证的核心能力（docs/18 竞品对比里的第一项），删掉等于把已交付的能力退回。

补丁满足 patches/README 的三条：模块拿不到符号（1）、不补就编译不过（2）、
改动 5 行 ≤ 30（3）。

## 代价

- 多一个上游补丁要跟着 rebase；上游若改同一片代码，`git apply` 会在发版前报冲突。
- 上游若自己加了同名 API，本补丁要撤（撤法写在同名 `.md`）。

## 复核触发条件

1. 上游出现同名 getter 或等价读法：删补丁，ADR 标"被上游取代"。
2. 补丁超过 5 行或需要碰 `_update_time_scale` 的实现：说明不是"缺一个读接口"，
   重新评估是否该把 runtime 工具的能力退回。
3. `rebase-check.py` 在连续两个上游版本上冲突：考虑把该工具降级为"只写不读"，
   并把 `frozen` 从 `runtime.state.get` 移除（需同步 specs 与 docs）。
