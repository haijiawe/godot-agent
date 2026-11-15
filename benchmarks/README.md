<!--
dir
purpose: 性能基准与回归门槛（docs/08 的预算表在这里被验证）
owner: root
layer: 5
depends: [engine, control-plane]
forbidden: []
-->
# benchmarks/ — 性能基准

[../docs/08-performance.md](../docs/08-performance.md) 里写了预算。这个目录负责证明
**预算没有被违反**，以及**没有悄悄退化**。

## 四条基准（对应 docs/08 的三段时间模型）

| 基准 | 量什么 | 预算 | 为什么要它 |
|---|---|---|---|
| `b1_idle` | 空闲时每帧开销 | ≤ 20 µs | 装了这个模块不能让编辑器变卡 |
| `b2_rpc_roundtrip` | 一次空调用（`engine.info`）的端到端时延 | p50 ≤ 1.5 ms, p99 ≤ 6 ms | 包含一次主线程切换 |
| `b3_scene_read` | `scene.tree.get` 在 5,000 节点场景上 | p50 ≤ 8 ms | 序列化是主要成本 |
| `b4_undo_cycle` | 建 100 个节点 + 一次撤销 | ≤ 60 ms | 撤销路径不能成为瓶颈 |

## 怎么量

```powershell
python benchmarks\run.py --suite quick     # b1 + b2，日常用
python benchmarks\run.py --suite full      # 全部，改动前后各跑一次
python benchmarks\run.py --compare baseline.json   # 出退化报告
```

结果写 `benchmarks/results/<日期>-<commit>.json`，`baseline.json` 是当前基线。

## 回归门槛

**任一指标相对基线退化 > 20% → 失败。** 这不是建议，是 CI 条件。

退化时的判断顺序：

1. 是不是基准本身变了（场景节点数、机器状态）→ 先排除
2. 是不是多了主线程往返 → 看 `agent.stats` 的 `main_thread_ops`
3. 是不是序列化变慢了 → 看 `b3` 单独跑是否也慢
4. 是不是加了锁 → 看 `agent.stats` 的等待时间

## 反模式

- ❌ 只报平均值。**必须报 p50/p99**，平均值会掩盖长尾。
- ❌ 在 debug 构建上量。`dev_build=yes` 会慢 3–10 倍，基准必须用 `target=editor`（或 release）。
- ❌ 拿"只跑一次"的数字当结论。每个基准至少 200 次采样，去掉预热。
- ❌ 改变基准却不同步更新 `baseline.json` 并说明原因。

## 状态

⬜ 尚未创建（M1 之后开始有可量的东西；见 [../docs/11-roadmap.md](../docs/11-roadmap.md) M2/M4）。