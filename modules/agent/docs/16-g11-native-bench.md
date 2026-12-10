# 16 · G11：v1/v2 同机基准与 50 节点真实闭环

> 状态：**G11 完成，结论是“先修性能，不扩域”**。同一台机器、同一夹具、同一 Python 客户端下，v2 的 C++ 工具核心与 v1 同量级，但 v2 的外部批量路径没有证明更快：100 节点创建/重做的客户端 p50 约为 v1 的 2 倍，读取 p99 57 ms 超过 v2 自己写的 20 ms RTT 预算。真实 50 节点闭环 44 项 PASS，并修掉了一个外部参数数字归一化缺陷。**G12 已按本文 §7 修掉外部批量路径与尾部，复测结果见 [17-g12-performance.md](17-g12-performance.md)**。

## 1. 为什么要做 G11

G10 之后 v2 已经有 28 个工具、任务计划、验收证据和原生 Workbench。但“v2 是原生的、性能最强”一直是设计主张，不是测量结论。G11 只回答两个问题：

1. 同样的场景写操作，v2 的引擎内路径是否真的比 v1 快？
2. v2 的任务计划 + 证据验收能不能跑完一条真实开发闭环？

不在这一阶段加 animation/tilemap/audio 工具；先证明或推翻性能主张。

## 2. 同机基准方法

| 项 | 设置 |
|---|---|
| 机器 | `PC-20261125ICGY`，20 线程，Windows，Python 3.15.2 |
| 夹具 | `benchmarks/fixtures/g11-project`，根节点 `Main`（`Node3D`）+ `Anchor` |
| 节点数 | 100（v1 `scene.node.create count` 上限 100） |
| 轮次 | 每档 30 轮；每轮 create → undo → redo → cleanup undo |
| 读分发 | 100 次 warmup + 300 次 `scene.tree.get` / `scene.query`，深度 0 |
| v1 | `dist/godot.windows.editor.x86_64.console.exe`，commit `7420875`，WebSocket JSON-RPC |
| v2 | `bin/godot.windows.editor.x86_64.console.exe`，基线 `8f41691` + G11 工作树（本文所在提交为准），NDJSON JSON-RPC |
| 计时 | 客户端 `perf_counter_ns` 往返；另记引擎自报 `ms` / `elapsed_ms`（1 ms 粒度，只作方向） |

等价操作：

- v1：一次 `scene.node.create {count:100}`，一个 `UndoRedo` action；`editor.undo/redo steps=1`。
- v2：一次 `scene.mutate` 100 个 `create` 操作，一个 `UndoRedo` action；`editor.undo mode=undo/redo steps=1`。
- 两边都不带逐节点属性，避免把位置数组的 JSON 体积算成 C++ 执行差异。

复现：

```powershell
python benchmarks/g11_native.py --v1-root ..\godot-agent-main --nodes 100 --rounds 30
```

原始数据：`benchmarks/g11_results.json`。

## 3. 结果

客户端往返，单位 ms：

| 工作负载 | v1 p50 | v1 p95 | v1 p99 | v2 p50 | v2 p95 | v2 p99 | v2/v1 p50 |
|---|---:|---:|---:|---:|---:|---:|---:|
| 创建 100 节点 | 10.07 | 12.15 | 13.58 | 20.46 | 53.89 | 61.65 | **2.03×** |
| undo 整批 | 7.86 | 11.38 | 13.06 | 3.56 | 29.05 | 40.62 | **0.45×** |
| redo 整批 | 8.04 | 10.02 | 10.88 | 17.96 | 50.39 | 57.99 | **2.23×** |
| 读分发 | 7.00 | 8.08 | 8.27 | 8.16 | 42.14 | 57.41 | 1.17× |

引擎自报 p50，单位 ms：

| 操作 | v1 | v2 |
|---|---:|---:|
| create 100 | 3 | 4 |
| undo | 1 | 2 |
| redo | 1 | 0 |

怎么读这张表：

- **C++ 核心不是 2 倍差距**。引擎自报 create 3 ms vs 4 ms、undo 1 ms vs 2 ms，差距在 1 ms 粒度内；客户端看到的 2 倍主要来自外部批量参数编码、传输和尾部停顿。
- **v2 创建/重做的批量外部路径确实更慢**。v1 的 `count` 是一个整数快路径；v2 要传 100 个操作对象，再在引擎里逐项校验。这是“高层工具”与“紧凑批量接口”的取舍，不是纯 C++ 性能。
- **v2 undo 更快，但不足以证明整体最快**。v2 每轮 undo p50 3.56 ms，v1 7.86 ms；但 v2 的 p99 40.62 ms，尾部比中位数差一个数量级。
- **v2 读分发 p99 57.41 ms，超过 `docs/00-plan.md` §8 的 20 ms 全链路 RTT 预算**。在定位并修掉这个尾部之前，不能对外说 v2 性能最强。

口径限制：

- 客户端往返包含 WebSocket / NDJSON 编解码和 Python 客户端开销；这是外部 agent 的真实体验，但不是纯引擎 CPU 时间。
- 引擎自报是 1 ms 整数，不能拿来算微秒级差异；表里的 3 vs 4 ms 只能说明“同量级”。
- 同一台机器上重复跑会出现 20%–100% 的波动，尤其是 p95/p99；所以本文只把 **30 轮 p50 的方向**当作结论，不把单次极值当稳定性能。

## 4. 50 节点真实闭环

`tests/g11_workflow.py` 在临时工程里跑完整流程，44 项 PASS / 0 FAIL：

```text
scene.open
→ task.plan（7 步 / 7 条验收）
→ scene.mutate 创建 50 个 MeshInstance3D
→ resource.mutate 创建 StandardMaterial3D
→ resource.save 保存 res://g11_material.tres
→ scene.mutate 给 50 个节点挂 material_override
→ scene.save 保存 main.tscn
→ editor.undo 2 步（移除 50 个节点 + 材质引用）
→ editor.undo mode=redo 2 步（恢复 50 个节点 + 材质引用）
→ task.verify（每条验收引用本任务步骤里的成功 call_id）
→ done
```

判据不是工具自述：

- 从 `scene.query` 回读 50 个节点，类型全部是 `MeshInstance3D`；
- 从 `main.tscn` 磁盘文本确认 50 个 `G11Node_` 和 `g11_material.tres` 引用；
- 从 `g11_material.tres` 磁盘文本确认 `albedo_color`；
- undo 后节点数为 0，redo 后恢复 50；
- `task.verify` 的 7 条 acceptance 全部带 `call_id` 证据，状态从 `verifying` 进 `done`；
- `done` 后再次 `task.verify` 返回 `precondition_failed`。

日志：`%TEMP%\g11-workflow-1.out`（44 PASS）。

## 5. 过程中修掉的真实缺陷

第一次跑到“给 50 个节点挂材质”时，`scene.mutate` 返回：

```text
invalid_params: set property is invalid
expected: {"handle": <resource handle>} or null
got: Dictionary
```

根因不是 `scene.mutate` 的对象属性校验，而是 **外部 NDJSON 入口没有对 `arguments` 做递归数字归一化**。Godot 的 JSON 解析把 `{"handle": 1}` 里的 `1` 变成 `FLOAT`，而 `scene_mutate.cpp` 的对象属性路径要求 `Variant::INT`；内部 GDScript 探针传的是 int，所以 G3b 一直没暴露。

修复：`external/external_server.cpp` 在 `tools/call` 入口对 `arguments` 调用 `normalize_json_value()`，与 LLM 工具循环走同一条归一化路径。修完后 50 节点闭环通过；G7/G8/G9/G10 回归也通过。

这是 G11 的价值之一：真实外部客户端和内部探针走的不是同一条参数类型路径。

## 6. 同构建回归

| 套件 | 结果 |
|---|---|
| G7 外部 NDJSON | PASS（10 组） |
| G8 编辑器/任务 | 50 PASS / 0 FAIL |
| G9 任务面板/回填 | PASS（43 项） |
| G10 验收闭环 | PASS（52 项） |
| G11 工作流 | 44 PASS / 0 FAIL |

构建：`%TEMP%\g11-build-1.log`，`BUILD_EXIT=0`，57.98 s（增量，仅 `external_server.cpp` + 链接）。

## 7. 方向结论

**继续 v2，但下一阶段 G12 做性能，不补域。**

G11 证明了两件事：

1. v2 的原生 C++ 工具核心没有输给 v1；但“原生”本身不自动等于“外部调用最快”。
2. v2 真正区别于 v1 的是任务计划 + 证据验收 + 原生 Workbench，这条闭环已经能跑完 50 节点真实任务；这是 v1 没有的产品能力。

因此优先级调整为：

1. **先修外部批量路径**：给 `scene.mutate` 增加紧凑批量编码或 count 快路径，避免 100 个操作对象的 JSON 体积；目标是把 create/redo 的客户端 p50 拉回 v1 水平。
2. **再修尾部**：定位 v2 读分发 p99 57 ms 的来源（外部桥轮询、主线程卡顿、测试客户端），把全链路 p99 压到 20 ms 预算内。
3. **最后才扩域**：animation / tilemap / audio 的高层封装放到性能闸门之后；否则只是把 v1 的 114 个工具用更慢的外部路径重写一遍。

一句话：**v2 的方向是对的，但不是“已经最快”；G12 的验收标准应该是延迟预算，而不是工具数量。**

## 8. 发布包验证

| 项 | 结果 |
|---|---|
| 包 | `dist/godot-agent-v2-<commit>.zip`（约 74.8 MB），单根 `godot-agent-v2/` |
| `package.py --check --with-exe` | 11 项 PASS（必选文件、commit、28 工具、zip 可读、单根、manifest、包 README、无绝对路径、无仓库状态、大小、引擎二进制） |
| 包内 G11 | `G11_RESULT=PASS PASS=44 FAIL=0` |
| 包内 G10 | `G10_RESULT=PASS`（52 项） |
| 包内 G9 | `G9_RESULT=PASS`（43 项） |
| 包内 G8 | `G8_RESULT=PASS`，`G8_FAILURES=0`（50 项） |
| 包内 G7 | `G7_RESULT=PASS`（10 组） |

包内测试从包根目录运行，命令形如：

```powershell
python tests/g11_workflow.py --exe bin\godot.windows.editor.x86_64.console.exe
```

注意：本机把包解压到 `%TEMP%` 深路径时，console 包装器会报
“Main executable ... not found”，但同一份二进制复制到短路径后正常运行；包内容与
哈希均正确。这是 Windows 路径/启动环境的已知问题，不是 G11 功能回归；发布包应解压到
普通用户目录，避免超长临时路径。
