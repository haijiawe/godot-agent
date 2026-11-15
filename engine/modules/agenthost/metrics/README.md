<!--
dir
purpose: 固定桶直方图与计数器：p50/p99 统计，无锁写
owner: engine
layer: 1
depends: []
forbidden: [io, dispatch, undo, editor]
-->
# engine/modules/agenthost/metrics/ — 统计原语

## 放什么

- `Histogram`：64 个指数桶 + 1 个溢出桶的固定桶直方图。
  写入只做 `relaxed` 原子加，读出一致性靠"扫一遍桶"解决，
  因此**写侧无锁、不分配内存、不阻塞**——可以放在热路径上。
- 将来：计数器（`Counter`）、简单的耗时哨兵（作用域计时器）。

## 不放什么

- 不做导出格式（Prometheus / JSON 编码）、不写文件、不联网：编码属于 `protocol/`
  与控制面，本目录只回答"现在是多少"。
- 不 `#include` 任何引擎头文件，也不 include `io/`、`dispatch/`、`undo/`、`editor/`。
  这是本目录最重要的性质：**零依赖、可独立编译、可独立单测**。
- 不做采样（采样式统计会丢掉 p99 的尾巴，而 p99 正是我们要的）。

## 当前文件

| 文件 | 内容 |
|---|---|
| `histogram.h` / `.cpp` | `agenthost::Histogram`：`observe` / `count` / `sum` / `min` / `max` / `percentile` / `reset` / `merge` |

## 精度说明（用之前先知道）

桶是 2 的幂：值 `v` 落在桶 `floor(log2(v)) + 1`，该桶表示 `[2^(k-1), 2^k - 1]`。
`percentile()` 返回所选桶的**上界**，所以 p99 是"保守偏大"的值，
误差最多一个桶（≤ 2 倍）。这正是延迟监控想要的方向：宁可报高，不要报低。

`sum` 与 `count` 用 `uint64_t`，热路径上长跑会溢出（`sum` 溢出会静默回绕）；
需要长时间累计时，由调用方定期 `reset()` 或改成每秒一个直方图对象。

## 谁依赖它

`runtime/`、`io/`、`dispatch/`、`event/`、`tools/`（layer 1 是底座）。
反过来本目录不依赖任何人，所以 `tests/unit/` 可以只 link 这两个文件就做单测。