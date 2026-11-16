<!--
dir
purpose: 性能基准与回归门槛（docs/08 的预算表在这里被验证）
owner: root
layer: 5
depends: [engine, control-plane]
forbidden: []
-->
# benchmarks/ — 性能基准与回归门槛

[../docs/08-performance.md](../docs/08-performance.md) 写了预算。这个目录负责两件事：
**证明预算达标**，以及**证明没有悄悄退化**。

所有脚本纯标准库 Python 3（无 pytest / websockets / requests）。连不上的时候
一律给可读诊断并 `exit 2`，不抛栈。

## 一、怎么跑

```powershell
# 一次性：告诉脚本引擎在哪（必须用 *.console.exe，日志才能被看见）
$env:GODOT_EXE = '<引擎目录>\bin\godot.windows.editor.x86_64.console.exe'

# 日常：约 25 秒，rtt + 小矩阵（不覆盖基线）
python benchmarks\run.py --suite quick --no-baseline --build-params "target=editor dev_build=no"

# 改动前后各跑一次：rtt 300 样本 + 完整矩阵（4×3），并写成基线
python benchmarks\run.py --suite full --build-params "target=editor dev_build=no" --label "before-refactor"

# 跑完顺便和基线比（退化 > 20% 时 exit 1）
python benchmarks\run.py --suite full --compare benchmarks\baseline.json

# 不重跑，只比现有 .work 里的结果
python benchmarks\baseline.py --compare benchmarks\baseline.json

# 清掉生成物
python benchmarks\run.py --clean
```

`run.py` 会依次做：生成夹具 → 预检（清残留/查端口/查 exe 锁）→ 起引擎 →
跑 `bench_rtt.py` 与 `bench_tree.py` → **收尸** → 调 `baseline.py` 汇总。
收尸复用 [../tests/integration/run_engine.py](../tests/integration/run_engine.py)
的 `taskkill /T /F` 实现——`.console.exe` 会派生真正的 `.exe`，只杀包装进程会
让端口一直被占、`bin\*.exe` 一直被锁（下次 scons 会报"拒绝访问"）。

| 脚本 | 单独用法 | 作用 |
|---|---|---|
| `run.py` | `--suite quick\|full`、`--compare`、`--no-start`、`--clean` | 唯一入口，管进程生命周期 |
| `gen_scene.py` | `--nodes 1000 --depth 8 --verify` | 生成压力夹具 `.tscn` 并可用真引擎自查 |
| `bench_rtt.py` | `--samples 200 --warmup 20` | 往返时延 p50/p95/p99/max + 帧地板 + 批量摊薄 |
| `bench_tree.py` | `--depths 0,2,4,8 --limits 100,500,5000` | `scene.tree.get` 矩阵，含节点数/truncated |
| `baseline.py` | `--compare`、`--threshold 20`、`--label` | 汇总成基线 / 判退化 |
| `common.py` | —（被 import） | 连引擎、分位数、机器信息、异常兜底 |

退出码统一：`0` 通过 / `1` 有指标退化 / `2` 环境没好 / `3` 预检没过 /
`4` exe 被锁 / `5` 收尸不干净。

## 二、每个数字是什么意思

三段时间模型里，**客户端只能看见总和**。所以每个数字都要标明它覆盖了哪一段：

| 数字 | 来源 | 覆盖哪段 | 怎么读 |
|---|---|---|---|
| `trip p50/p95/p99` | 客户端 `perf_counter_ns` 前后夹一次 `call()` | 序列化 + socket + **等帧** + 引擎内执行 + 反序列化 | 想知道"agent 等多久才有答复"看这个 |
| `frame.frame_interval_ms` | 引擎自报 fps 换算 | 主循环一帧的时长 | **往返的结构性地板**：一次往返至少等一帧 |
| `batch.per_call_ms` | 一次 batch 里塞 N 条，摊薄 | 去掉帧等待后每条的真实成本 | 想知道"实现本身快不快"看这个 |
| `engine`（树的表格里） | 引擎自报 `tools.call` 的 `ms` | 只有引擎内执行的排队+执行 | 整数毫秒，`0` 表示 <1 ms |
| `agents latency p50/p99` | 引擎直方图 | 每帧工具预算用量 | **不是**本次调用耗时，别和 trip 混用 |
| `nodes` / `total` / `trunc` | 工具返回值 | 结果规模 | 判退化时要先确认这几个没变，否则比的是不同的活 |

**引擎内处理与网络/等待怎么分开**：`trip - batch.per_call_ms` 就是"帧等待 + 网络"，
`batch.per_call_ms` 才是实现成本，`engine` 是引擎自报的执行毫秒（分辨率 1 ms，
所以小于 1 ms 时它恒为 0）。

### 已实测的一个关键事实：往返被主循环帧率钉住

`agenthost` 的收发挂在 `SceneTree::process_frame` 上
（`engine/modules/agenthost/runtime/agent_runtime.cpp:178-179` 连接、`:191` 每帧排空），
所以**一次往返最少要等一个主循环帧**。

本机实测（1000 节点夹具，`target=editor`）：

| 指标 | 数值 |
|---|---|
| `agent.stats` trip p50 | **6.973 ms** |
| 引擎自报 fps | **144** → 帧间隔 **6.944 ms** |
| trip p50 / 帧间隔 | **1.00** |
| 批量 50 条一次往返 | 21.6 ms，摊薄 **0.43 ms/条** |

结论：`p50 ≈ 1 × 帧间隔`，说明**往返时延几乎全部是等帧**；把 50 条打成一个 batch
只等一帧，摊薄后 0.43 ms/条才是真实分发成本。所以 docs/08 里 `trip_us` 的
`p50 ≤ 3 ms` 在"每帧轮询"这套传输下**不可达**（帧间隔本身就 > 3 ms）——
要达标必须改成事件驱动或强制批量，属于传输模型问题，不是把序列化写快能解决的。
`bench_rtt.py` / `bench_tree.py` 会自动检测这种"贴住帧地板"的情况并说明，
而不是让你误以为实现退化了。

## 三、回归门槛怎么用

**任一指标相对基线退化 > 20% → `exit 1`。** 这是 docs/08 的 CI 条件。

```powershell
# 1) 改代码前，确认基线是干净的（且是你想比的那台机器/那个构建）
python benchmarks\run.py --suite quick --label "before-refactor"

# 2) 改完再跑一次并比对
python benchmarks\run.py --suite quick --compare benchmarks\baseline.json
```

判定的三条纪律：

1. **只比两边都有的指标**。新增基准不算退化；基线里有、现在没有的会单独列出来
   （通常意味着基准改名了，需要人确认）。
2. **必须同 suite 比**。`quick` 与 `full` 的采样次数（3 vs 5）和矩阵范围都不同，
   同一格子的方差也不同——实测把 quick 基线拿去比 full，会报 **+140% 的假退化**。
   跨 suite 比对会被直接拒绝（`exit 2`），要强行比得加 `--ignore-suite`，
   此时结论只当参考。
3. **环境不一致会 WARN 但继续**。换机器/换构建参数后数字不可比，必须重录基线。
4. **规模类指标（`nodes`、`count`）只报变化，不判退化**。节点数从 42 变 8 是
   "量的不是同一件事"，不是"变快了"。

仓库里提交的 `baseline.json` 用 **`--suite full`** 录制（改动前后比对用 full）；
日常快速自检用 `--suite quick --no-baseline`，不覆盖基线。

退化时的排查顺序（`baseline.py` 会自动打印）：

1. 基准本身变了？节点数、机器是否同一台、有没有别的程序抢 CPU
2. 是不是多了主线程往返？看 `rtt` 的引擎自报 `requests` 与树的 `engine` 列
3. 是不是序列化变慢？看树里**大 limit 的格子**是否一起变慢
4. 是不是加了锁/多了一次 Variant 拷贝？看 `engine` 与 `trip` 的差是否变大

> 为什么门槛用 p95/p99 而不是均值：均值会被少数极慢样本摊平，
> 而 agent 的超时是**单次**触发的——一次 200 ms 的停顿就够让工具调用失败，
> 均值再好看也没用。

## 四、这些数字在什么条件下才有意义

不写清前提的基准数字等于没有数字。本目录的数字只在以下条件可比：

| 条件 | 说明 |
|---|---|
| **构建** | `target=editor`；**绝不能**用 `dev_build=yes`（慢 3–10 倍）。`--build-params` 会写进基线，比对时不一致会 WARN |
| **机器** | 同一台、同样的后台负载。本机：i5-14600KF（20 逻辑核）/ 31.8 GB |
| **引擎二进制** | 必须包含 agenthost 模块；`engine_version` 与 `git_commit` 都记在基线里 |
| **夹具** | 1000 节点 / 最大深度 8（`gen_scene.py` 生成）；换了夹具就要重录基线 |
| **headless** | 全部在 `--headless --editor` 下测。有窗口时帧率受 vsync 影响，数字完全不同 |
| **场景已打开** | headless 启动不会自动打开场景；`run.py` 把 `.tscn` 作为位置参数传，否则 `scene.tree.get` 拿不到那棵树 |

## 五、`.work/` 是生成物，不进版本库

`benchmarks/.work/` 里是**生成出来**的夹具和中间结果：`stress.tscn`、
`project.godot`、`_verify.gd`、`rtt.json`、`tree.json`。

- **不是**构建产物，**不是**测试夹具源文件 —— 是压力夹具，随时可删可重建。
- 不要提交它：`.gitignore` 已忽略，`layout.toml` 的 `skip_dirs` 也含 `.work`。
- 重新生成：

  ```powershell
  python benchmarks\gen_scene.py --nodes 1000 --depth 8
  # 或直接跑 run.py，它每轮都会重新生成
  ```

- 一键清掉：`python benchmarks\run.py --clean`

`gen_scene.py --verify` 会用**真引擎**加载一遍生成的场景并打印节点数，
用来证明夹具没坏：

```
VERIFY_NODES=1000
VERIFY_DEPTH=8
VERIFY_LOAD_US=9464        # 引擎自报加载耗时 9.5 ms
```

## 反模式

- ❌ 只报平均值。必须报 p50/p99，均值会掩盖长尾。
- ❌ 在 `dev_build=yes` 上量。基准必须用 `target=editor`（或 release）。
- ❌ 拿"只跑一次"的数字当结论。默认 200 次采样 + 20 次热身，热身不计入。
- ❌ 改了基准却不同步重录 `baseline.json` 并说明原因。
- ❌ 把 `trip` 当成"引擎快慢"。它主要包含**等帧**，看 `batch.per_call_ms` 和 `engine`。
- ❌ 不声明构建参数就比数字。`--build-params` 留空时基线记 `unknown`，跨构建比对无意义。

## 状态

✅ 可运行（M1 阶段）。`bench_rtt` / `bench_tree` / `baseline` 已在真引擎上跑通，
`baseline.json` 是首份基线（suite=quick）。

尚未覆盖（等对应能力出现后再加）：`b1_idle` 空闲每帧开销、`b4_undo_cycle` 撤销周期
（M3 才有撤销）、`dispatch_bench`（引擎内 C++ 直测，不经过网络）。