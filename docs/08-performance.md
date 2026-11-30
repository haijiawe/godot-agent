# 08 · 性能

"性能优先"必须先定义"哪个性能"，否则会优化错地方。

## 1. 先把话说清楚：三段时间，只有一个是我们能控的

```
┌──────────┐   ┌─────────────┐   ┌──────────────┐   ┌──────────┐
│  LLM 思考 │──▶│  线协议往返  │──▶│  引擎内执行   │──▶│  LLM 思考 │
│ 300–3000ms│   │  1–10 ms    │   │  50µs–50ms   │   │          │
└──────────┘   └─────────────┘   └──────────────┘   └──────────┘
       ↑ 不可控            ↑ 我们可控        ↑ 我们可控
```

- **LLM 往返**（300–3000 ms）：不可控。所以"减少往返次数"比"减少单次耗时"重要 10 倍。
- **线协议往返**（本机 1–10 ms）：可控，靠减少 syscall 和帧数。
- **引擎内执行**（50 µs–50 ms）：可控，靠 C++ 直调、避免编组、避免 GDScript。

**结论：优化优先级 = 减少往返次数 > 降低单次延迟 > 降低 CPU 占用。**

这条决定了后面所有设计：批量优先、默认值齐全、事件推送代替轮询。

## 2. 预算表（写死，CI 卡）

| 指标 | p50 | p99 | 上限 | 怎么量 |
|---|---|---|---|---|
| `dispatch_us` 工具分发（主线程已拿到参数→返回结果） | **≤ 50 µs** | **≤ 250 µs** | 1 ms | 引擎内直方图 |
| `trip_us` 全链路（客户端发出→收到响应） | **≤ 3 ms** | **≤ 10 ms** | 30 ms | benchmark 客户端 |
| IO 线程单请求处理（解帧+校验+投递） | ≤ 200 µs | ≤ 800 µs | 2 ms | 引擎内直方图 |
| 主线程单帧工具总耗时 | ≤ 1 ms | ≤ 4 ms | 8 ms | 每帧累计 |
| 空闲时每帧额外开销 | ≤ 20 µs | ≤ 50 µs | 100 µs | `Main::iteration` 内打点 |
| `tools.list`（schema 全量，60 工具） | ≤ 15 ms | ≤ 40 ms | 100 ms | benchmark |
| `scene.tree.get`（1000 节点，depth=1） | ≤ 3 ms | ≤ 8 ms | 20 ms | benchmark |
| 内存占用（模块自身） | ≤ 4 MB | — | 16 MB | `engine.stats` |

**"空闲时每帧额外开销 ≤ 20 µs"是最容易被忽略的一条。**
一个 agent 监听器不应该让游戏掉 1 帧。做法：没有待处理请求时，
每帧只做一次原子标志检查，不遍历、不加锁、不分配。

### 2.1 实测基线（2026-11-16，M1/M3 落地后的当前状态）

工具：`python benchmarks\bench_rtt.py --port 4161 --samples 300 --warmup 30`
（方法 `agent.stats`，headless 编辑器，`target=editor`、非 dev_build）。

| 指标 | 实测 | 预算 | 结论 |
|---|---|---|---|
| 全链路 RTT p50 | **7.482 ms** | ≤ 3 ms | ✗ 超 2.5× |
| 全链路 RTT p95 | 18.503 ms | — | |
| 全链路 RTT p99 | **25.389 ms** | ≤ 10 ms | ✗ 超 2.5× |
| 全链路 RTT max | 27.554 ms | ≤ 30 ms | ✓ |
| 全链路 RTT min | **0.266 ms** | — | ← 关键线索 |
| 引擎自报每帧工具耗时 p50 | **31 µs** | ≤ 50 µs | ✓ |
| 引擎自报每帧工具耗时 p99 | 511 µs | ≤ 250 µs | ✗ 略超 |
| 引擎自报每帧工具耗时 max | 3006 µs | 1 ms | ✗ 超 3× |

**怎么读这张表**：引擎里真正干活的只有 31 µs（p50），而客户端看到的是 7.5 ms ——
**99% 以上的时间不在我们代码里**。差值去哪了：

```
请求到达 socket ──等待主线程下一次 poll──> 引擎执行 31µs ──> 回包
                  ↑ 这一段是 p50 的全部来源
```

编辑器主循环大约 60 fps（16.7 ms/帧），请求在任何时刻到达，平均要等半帧 ≈ 8 ms。
实测 p50 = 7.5 ms 与此吻合。而 `min = 0.266 ms` 证明**运气好时**（请求正好在 poll 前到达）
全链路可以做到亚毫秒 —— 说明协议、编解码、引擎执行都不慢，慢的是"什么时候被处理"。

**结论（直接决定下一步做什么）**：
1. 这条 RTT 预算是**主线程轮询模型**的结构性下限，靠优化 C++ 热路径**不可能**达标。
   唯一的解法是 M4 的独立 IO 线程：socket 读取不再等主线程帧，请求一到就解析、
   编组投递，主线程只负责执行那 31 µs。
2. 在 M4 落地前，`docs/08` 的 `trip_us` 预算应视为"未达标、已知原因、有明确修复路径"，
   而不是"实现有 bug"。CI 里这条可以先记 warn（别关掉：关掉就再也没人看它了）。
3. 每帧工具耗时 p99 = 511 µs / max = 3006 µs 超标，说明**偶发的重工具**（首次反射
   `engine.classdb.describe`、大场景 `scene.tree.get`）会吃掉一帧的预算。M4 之后这些
   应该挪到 worker 或分片。当前 `max_peers=4` + 单连接下还能接受，但这是下一个要压的点。

### 2.2 M4 IO 线程的 A/B 实测（2026-11-16，验收线已达成）

工具：`python benchmarks\bench_rtt.py --io-thread both --ab-rounds 3 --start`
（同一二进制内交替 `--agent-no-io-thread` / `--agent-io-thread`，
1000 节点夹具，300 样本 / 30 热身，**不过滤慢样本**）。前三次测量：

| 次序 | 二进制 sha256_16 | 轮数 | off p50 | on p50 | p50 变化 | p95 off→on | p99 off→on |
|---|---|---|---|---|---|---|---|
| 1 | `d79255b9…` | 2 | 10.837 ms | **0.816 ms** | −92.5% | 15.2→15.3 | 16.0→16.6 |
| 2 | `d79255b9…` | 2 | 6.978 ms | **6.023 ms** | −13.7% | 17.2→8.2 | 34.5→13.0 |
| 3 | `530dc432…` | 3 | 6.996 ms | **4.637 ms** | −33.7% | 11.0→13.1 | 16.3→20.1 |

**能说的**：p50 方向一致，三次都是开 IO 线程更快。

**不能说的（诚实结论）**：
1. **p50 ≤ 3 ms 的验收线没达成**，最好一次 4.637 ms。原因是帧地板还在：
   `platform/windows/os_windows.cpp` 的 `add_frame_delay()` 在 headless 下无条件睡
   `low_processor_mode_sleep_usec`（默认 6900 µs），响应仍要等一帧边界才能被主线程发出去。
2. **不能宣称尾部改善**。三次 p95/p99 分别持平、变好、变差各一次；第 3 次 on 档的
   引擎自报每帧预算 p99 从 127 µs 跳到 **1023 µs**（8 倍）——IO 线程把活攒批交给主线程，
   主线程瞬时占用反而更尖。这是"搬线程"的固有代价，不是 bug。
3. **第 1、2 次是同一二进制，结论幅度却差 7 倍**（92.5% vs 13.7%）。第 1 次赶上并发
   编译，它的 off 档 p50 比另两次高一半。→ **跑 A/B 的硬前提是机器上没有别的构建任务**，
   否则 p50 不可复现。这是当前最大的方法学风险，比代码缺陷更值得记住。

**要真进 3 ms，下一步不是再搬代码，而是让 `thread=any` 的方法跨线程执行**：
`agent.stats`、`tools.list`、`tools.schema` 这类只读元信息方法完全不碰场景树，
现在也排在主线程队列里等同一个帧边界。让它们在 IO 线程直接执行，才能绕开帧地板。

#### 第四次测量：快路径接上之后（p50 ≤ 3 ms 达成，默认值已翻）

`dispatch/dispatcher_fastpath.cpp` 把这些 `thread=any` 方法搬到 IO 线程直接渲染之后，
在安静机器上重跑 `--io-thread both --ab-rounds 3`（每档 900 有效样本，交替后池化）：

| 指标 | off（`--agent-no-io-thread`） | on（默认） | 变化 |
|---|---|---|---|
| p50 | 6.977 ms | **1.993 ms** | 3.50× |
| p95 | 8.312 ms | **2.198 ms** | 3.78× |
| p99 | 14.016 ms | **2.590 ms** | 5.41× |
| max | 33.769 ms | **3.031 ms** | 11.14× |
| 引擎自报每帧 p50 | 63 µs | **31 µs** | 2.03× |
| 引擎自报每帧 p99 | 255 µs | **63 µs** | 4.05× |

p50 达标 → **`--agent-io-thread` 自 2026-11-16 起默认开**（`--agent-no-io-thread` 退回帧泵）。
与第三次 4.637 ms 的差距不是机器变快，而是那些方法不再回主线程排队：
绕开帧地板（`low_processor_mode_sleep_usec` 6900 µs）才是关键。

**为什么"off"必须显式传 `--agent-no-io-thread`**：翻默认值之前，基准脚本用
"off = 不加参数"表达关闭。翻完之后那样写会让两档都跑在 IO 线程上，对照表仍会
显示差别（纯噪声），结论会彻底错。基准脚本已改成两档都显式传参。

**三道验收闸门（`run.py` 已实现，缺一不可）**：

| 闸门 | 不通过会怎样 | 判据 |
|---|---|---|
| 变体真生效 | 参数没被识别，两次测的是同一配置 | 读 `engine.stats`（或 `agent.stats`）的 `io.io_thread`，off 必须 false、on 必须 true |
| 同一二进制 | 中间有人重编，差异混进构建差异 | 结果记 `engine_binary.sha256_16`，不一致即 `exit 2` |
| 交替 + 池化 | 先 off 后 on，机器漂移被算成 off 的效果 | `--ab-rounds` 交替取样，同配置样本合并后再算分位数 |

用"引擎有没有回显该参数"判断生效是不可靠的：默认不回显，日志里没有它既可能"不认识"
也可能"没打印"，这是两件事。

### 2.3 空闲帧预算与撤销周期（2026-11-30 实测）

**b1_idle.py**（demo-project，headless，空闲 3 秒，无并发构建）：

| 指标 | 实测 | docs/08 预算 | 判定 |
|---|---|---|---|
| `frame_budget` p50 | **1 µs** | ≤ 20 µs | ✅ |
| `frame_budget` p95 | **3 µs** | ≤ 50 µs | ✅ |
| `frame_budget` p99 | 127 µs | — | 记录 |
| `frame_budget` max | **159 µs** | ≤ 100 µs | ❌ 超 59 µs |

这 3 秒里走了 437 帧（145.7 fps）。p50/p95 说明空闲时确实只做一次排空检查；
max 159 µs 与 p99 127 µs 同量级，但**没有做逐帧归因**，不能断言它只出现在启动残余帧。
口径是 `engine.stats.agent.metrics.frame_budget` 的**累计直方图**，包含 dispatcher
每帧排空与超时扫描，因此是上界；要把 max 压进 100 µs，需要先定位长帧来源，
而不是继续抠空闲路径。

**b4_undo_cycle.py**（3 轮 create → set → delete → undo → 重做等价 → undo）：

| 操作 | 引擎自报 p50 | 客户端 trip p50 | 客户端 trip p95 |
|---|---|---|---|
| create | 0 ms（<1 ms） | 7.95 ms | 7.99 ms |
| set | 0 ms | 6.03 ms | 6.05 ms |
| delete | 0 ms | 8.03 ms | 8.13 ms |
| undo（删除） | 0 ms | 6.01 ms | 7.32 ms |
| 重做等价（再 delete） | 0 ms | 7.95 ms | 7.97 ms |
| undo2 | 0 ms | 6.06 ms | 6.10 ms |

`undo_seq` 逐轮递增（1,3,5,7,9,11；set 的 2/4/6 未收集），三轮状态断言全过：
undo 删除后 `position` 仍是 `(1,2,3)`。引擎自报全部落在 1 ms 分辨率以下，
**trip 6–8 ms 仍是主循环帧地板**，与 §2.1/§2.2 的结论一致。
注意：当前没有 `editor.redo` 工具，"重做"是再执行一次 delete 的新动作，
`b4` 结果里字段叫 `redo_equiv`，不冒充 redo 栈。

## 3. 线程模型对性能的影响

| 决策 | 为什么这样 | 替代方案的代价 |
|---|---|---|
| socket 在独立 IO 线程 | 主线程阻塞等网络 = 卡编辑器/掉帧 | 主线程 poll → 每帧几 ms 抖动 |
| 用 `MessageQueue::push_callablep` 编组 | 引擎自带、顺序保证、每帧 flush | 自建队列 → 要处理 flush 时机、重入 |
| IO 线程不阻塞等结果 | 阻塞 IO 线程 = 请求串行化 | 每请求等 1 帧 → trip 变 16 ms |
| 完成用 mutex+semaphore 通知 | 简单、无锁竞争（每次 ≤ 1 次） | 无锁 ring → 复杂，收益 < 5 µs |
| 读类工具可 `worker` | 并行，不吃主线程 | 全走主线程 → 大批查询串行 |

IO 线程的循环（伪代码）：

```cpp
while (running) {
    // 1. 收：poll 所有 peer（非阻塞，timeout 1ms）
    for (peer : peers) peer->poll();          // WebSocketPeer::poll()

    // 2. 有新帧就解析 + 投递（不等待结果）
    while (peer->has_frame()) { decode_and_push(peer); }

    // 3. 排空完成表（主线程刚写进去的结果）
    drain_completions();                       // 有锁，但只在有结果时

    // 4. 发：把每个 peer 的出站队列刷出去
    for (peer : peers) peer->flush_send_queue();

    // 5. 心跳与超时扫描（每 100 次循环一次，不一每帧都扫）
    if (++tick % 100 == 0) { check_timeouts(); }
}
```

关键：**第 3、4 步必须有界**。取最多 N 条，剩下下轮处理，避免一次卡住。

## 4. 减少往返：三个具体手段

### 4.1 批量（最大的收益）

```json
[ {"id":1,"method":"scene.node.set","params":{...}},
  {"id":2,"method":"scene.node.set","params":{...}},
  ... 64 条 ]
```

1 次 WS 帧 vs 64 次。省 63 次往返 = 省 63 × (1–3 ms) = **60–190 ms**，
外加减少 63 次 LLM 决策。

### 4.2 默认值齐全（第二大的收益）

`MethodInfo` 里的默认值必须写进 schema。这样 agent 不需要
"先 describe 再构造完整参数"——**少一次往返就少 300–3000 ms 的 LLM 时间**。

### 4.3 事件推送代替轮询

```json
// 错：agent 每 100ms 问一次
{"method":"scene.tree.get","params":{"depth":3}}   // × 100 次/10s

// 对：订阅一次
{"method":"agent.subscribe","params":{"events":["scene.changed"]}}
```

轮询 10 秒 100 次往返 ≈ 0.3–1 秒纯开销 + 100 次 LLM token 消耗。

## 5. 引擎内执行的性能要点

### 5.1 不做的事（明确禁止）

| 禁止 | 为什么 |
|---|---|
| 工具实现里用 GDScript | 解释执行 + 类型检查，比 C++ 慢 50–500× |
| 返回全量属性字典 | `Node3D` 100+ 属性，序列化 + 传输 + LLM 上下文三重浪费 |
| 每次调用 `ClassDB` 重新反射 | `get_method_list` 内部有锁 + 遍历；必须缓存 |
| 每帧遍历整个场景树 | O(n)；有变更才有事件 |
| `String` 拼接构造 JSON | 大量临时分配；用 `Dictionary`/`Array` 直接构造 Variant |
| 大块数据 base64 | 33% 膨胀 + 一遍拷贝；走二进制帧 |

### 5.2 缓存策略

| 缓存 | 键 | 失效 |
|---|---|---|
| `MethodInfo` 表 | class name | 永不（启动时构建） |
| 工具 schema JSON | tool name | 永不 |
| `tools_etag` | 工具集版本号 | 注册新工具 |
| 属性默认值 | class name | 永不 |
| 节点路径 | `ObjectID` | 场景变更事件时清 |

**冷启动成本**：`tools.list` 本身不反射任何类——`detail=schema` 目前也**不在**列表里塞
schema（与 `params` 同形），完整 schema 要逐工具调 `tools.schema {name}` 才生成。
所以首次拉全量 schema 的成本是 N 次 `tools.schema` 各反射一次该工具涉及的类
（~60 个工具，实测预期 5–20 ms/工具），之后全缓存。

### 5.3 allocation 纪律

- 热路径不用 `String`，用 `StringName`（已 intern，比较是指针）
- 结果构造先在栈上 `Array`/`Dictionary`，一次 move 出去
- 每个请求的临时缓冲（解码用）由 IO 线程复用，不每次分配
- 大二进制用 `PackedByteArray` 一次分配

### 5.4 变体（Variant）成本

`Variant` 是 24 字节的 tagged union，赋值有原子引用计数（对 Object/Array/Dictionary）。
一次工具调用的 Variant 数量级：参数十个 + 结果几个 = 几十次 refcount。
**这不是瓶颈**（几十次原子操作 ≈ 1 µs），但**批量时要注意**：
64 个请求 × 每请求 30 个 Variant = 约 2000 次 refcount ≈ 20–50 µs。可接受。

真正要避免的是**深层嵌套的 Dictionary**——每个都是一次堆分配。

## 6. 长任务的正确做法

超过一帧预算（4 ms）的工作**必须**分片：

```cpp
// 错误：一次做 10000 个节点
for (int i = 0; i < 10000; i++) create_node(i);      // 主线程卡 200 ms

// 正确：分片 + 进度
class CreateManyTask : public AgentAsyncTask {
    int cursor = 0;
    void step(int64_t budget_usec) override {
        int64_t t0 = OS::get_singleton()->get_ticks_usec();
        while (cursor < total &&
               OS::get_singleton()->get_ticks_usec() - t0 < budget_usec) {
            create_node(cursor++);
            if ((cursor % 100) == 0) send_progress(cursor, total);
        }
        if (cursor == total) finish();
        else if (cancelled) finish_cancelled();
    }
};
```

`AgentHost` 每帧给所有活跃 task 分配预算（默认 4 ms 总预算，按 FIFO 瓜分）。

**没有分片的长任务 = 编辑器假死 = 用户强制结束 = 项目可能没保存。** 这是硬要求。

## 7. 测量方法

### 7.1 引擎内直方图（自己造，几十行）

```cpp
// core/metrics.h —— 固定桶，无锁写，读时快照
// 桶：0.5,1,2,5,10,20,50,100,200,500,1000,2000,5000,10000 µs, ∞
struct Histogram {
    std::atomic<uint32_t> buckets[N];
    std::atomic<uint64_t> count, sum_us, max_us;
    void add(int64_t us);                   // 单条 std::atomic::fetch_add
    Dictionary snapshot() const;            // {p50,p90,p99,max,count}
};
```

为什么不用 Tracy 做这个：Tracy 是**采样/时间轴**工具，适合"看这段为什么慢"，
不适合"长期统计 p99"。两个都要，各管一段。

### 7.2 Tracy（引擎自带，白拿）

```powershell
python -m SCons platform=windows target=editor dev_build=yes -j20 `
  profiler=tracy profiler_path=<tracy 根目录>
```

在工具分发路径上加标记：

```cpp
#include "core/profiling/profiling.h"
void Dispatcher::execute(const ToolCall &c) {
    GodotProfileZone("agenthost:dispatch");        // profiling.h:63
    GodotProfileZoneGrouped("agenthost", c.name);  // 按工具名分组
    ...
}
```

然后在 Tracy 里能看到：**agent 调用耗时 vs 渲染耗时 vs 物理耗时，在同一帧时间轴上**。
这是排查"agent 让帧掉了"最快的路径。

### 7.3 benchmark 工具（`benchmarks/`）

**当前真实存在的**（2026-11-16 核对）：

| 文件 | 量什么 | 状态 |
|---|---|---|
| `bench_rtt.py` | 全链路往返时延（方法 `agent.stats`），出 p50/p95/p99/max + 引擎自报对比 | ✅ 可跑，已有基线（见 §2.1） |
| `bench_tree.py` | `scene.tree.get` 在 100/500/5000 节点/深度下的矩阵 | ✅ 可跑（§7.1） |
| `b1_idle.py` | 空闲每帧 agent 占用（`frame_budget` 累计直方图） | ✅ §2.3 |
| `b4_undo_cycle.py` | create/set/delete/undo 的引擎自报与 trip | ✅ §2.3 |
| `common.py` | 引擎发现、连接、握手、分位数、JSON 落盘等公共件 | ✅ 复用中 |
| `gen_scene.py` | 生成压测场景 | ✅ |
| `.work/` | 中间产物（`project.godot`、`stress.tscn`、`rtt.json`），已在 `layout.toml` 的 `skip_dirs` 里 | 构建产物，不进版本库 |

```powershell
# 起引擎（headless，随便挑个端口），然后：
python benchmarks\bench_rtt.py --port 4161 --samples 300 --warmup 30
# 加 --strict 则超预算 exit 1（CI 用）；引擎没起来时 exit 2（没量到 ≠ 量到坏的）
```

**计划中但还没写的**（别照着这张表去跑，跑不到）：

| 基准 | 量什么 | 依赖 |
|---|---|---|
| `bench_tools_list.py` | `tools.list` 冷/热（`detail=params` vs `schema`）与 etag 命中率 | — |
| `bench_batch.py` | 1 vs 16 vs 64 批量 | 需要 batch 真实现（当前未测） |
| `dispatch_bench.cpp` | 纯分发开销（隔离传输，放进引擎 doctest） | `SCsub` 的 `if env["tests"]` 分支还没接 |

回归门槛：**任一指标退化 > 20% 则 CI 失败。** 在 M4 之前 `trip_us` 这条会一直红，
原因与修复路径写在 §2.1，别把它当成"实现有 bug"去乱改热路径。

## 8. 已知热点与预判

| 热点 | 预估成本 | 何时处理 | 手段 |
|---|---|---|---|
| `JSON` 解析（Godot `Variant` 版） | 1KB ≈ 5–15 µs | M2 测，M4 决定 | 若超标：msgpack 或轻量解析 |
| 逐工具 `tools.schema` 拉全量 schema | 200–800 KB JSON | M2 | etag + 只对真正要调的工具拉 |
| `scene.tree.get` 大子树 | O(n) | M3 | `depth` 上限 8、`limit` 5000、只返回非默认属性 |
| 每请求 Variant 分配 | 几十次 refcount | 可接受 | 复用缓冲 |
| 反射缓存锁 | 一次 mutex | 可接受 | 读写锁或无锁快照 |
| 二进制帧拷贝 | 2–4 MB 截图 | M4 | 避免中间 `String`，直接从 `PackedByteArray` 写 socket |

## 9. 反模式清单（见过太多）

| 反模式 | 后果 |
|---|---|
| "先让它跑起来，性能以后优化" | 以后永远没有"以后"；且架构定型后改不动 |
| 在主线程做 JSON 解析大文档 | 掉帧，用户骂 |
| 用 `print()` 调试热路径 | IO 锁 + 格式化，比工具本身慢 100× |
| 每帧轮询所有 peer 的所有状态 | 空闲 CPU 白烧 |
| 认为"LLM 慢所以引擎侧不用优化" | 32 个并发 agent 时引擎侧就是瓶颈 |
| 优化没测量的地方 | 浪费时间，还常把代码搞复杂 |

## 10. 一句话

> **引擎内 C++ 直调是性能的来源；减少往返是体验的来源。**
> 把这两件事做好，剩下的都是噪音。