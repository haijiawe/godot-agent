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

## 跨线程读（M4 起有实际用途）

内部的 `buckets[64]` / `total_count` / `total_sum` / `min_value` / `max_value`
**全是 `std::atomic<uint64_t>`**，所以 `observe`（主线程）与 `percentile`（IO 线程）
可以并发，不会撕裂。这不是碰巧——M4 的 `agent.stats` 快路径就是在 IO 线程上读
这三份直方图（见 `dispatch/dispatcher_fastpath.cpp`）。

但要注意两点：

1. **一致性不保证**。并发读期间各桶分别自增，你读到的是"某个瞬间的近似快照"，
   各分位数之间可能互相矛盾（例如 p99 比 max 大）。对监控无影响，但别拿它做
   精确断言。
2. **不要跨线程 `reset()`**。读侧并发是安全的，但"清零"与"正在读"之间没有协调，
   读到的会是清了一半的图。需要清零就回主线程做。

分位数取的是桶上界，所以 p95 与 p99 在样本少时经常相等（都落在同一个桶里）——
这是桶精度的正常表现，不代表采样出错。判断"尾部是否真的变好"要看 `max_us`
与样本数，不要只看 p99 一位小数。