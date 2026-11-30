# G0 验收记录

> 本文只记录 **G0 已实际跑出的证据**，不替代契约。参数与预算见
> [01-g0-contracts.md](01-g0-contracts.md)，测试分层与口径见
> [03-quality-gates.md](03-quality-gates.md)。

## 1. 结论

G0 最小闭环通过：`workspace.read`、`workspace.apply_patch`、`workspace.diagnostics`、
`scene.query`、`runtime.run` 五个工具与原生 `AgentDock` 已在 Godot 4.8 编辑器内跑通
“生成 Player 场景 → 查询 → 运行 → 截图 → 收尸”。连续 3 轮契约验收均为 10/10，
无头截图明确返回 `unsupported`，120 帧空闲预算通过。

G0 只证明**本机、单实例、单帧轮询**的最小链路；不证明多实例 Runtime、外部协议、
模型任务成功率或断电级持久化。

**当前状态（2026-12-01）**：本页 10/10 是历史证据；本轮在同一二进制上重跑，
功能 1–9 通过，第 10 项多次运行 `1 MB patch p50=41.0–93.3 ms`（高优先级仍
35.7 ms；最后一次 69.606 ms，`%TEMP%\g0-textbytes-only-1.out`）仍超 30 ms。
同机 HEAD 基线 `80.651 ms`，主机负载 69–90%；临时计时探针显示 patch 内部
parse/plan/write 约 `28–38 ms`。已优化 `preview_of`、`join_lines` 与
`text_to_bytes`，但当前仍不把 G0 记为全绿，详见 [HANDOFF.md](../HANDOFF.md)。

## 2. 环境与构建

| 项 | 值 |
|---|---|
| CPU | Intel Core i5-14600KF |
| 内存 | 31.8 GB |
| OS | Windows 11 专业版 10.0.26300 |
| 引擎 | Godot 4.8 beta，本地源码快照 `D:\godot-master\godot-master`；源目录无 `.git`，无法给出上游 commit |
| 二进制 | `D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe`，`4.8.beta.custom_build` |
| 构建 | `scons platform=windows target=editor accesskit=no d3d12=no module_agenthost_enabled=no module_agent_enabled=yes -j6` |
| 分支 | `v2`，工作树 `E:\GitHub\我的项目\godot-agent-v2-wt` |

构建必须显式关闭 v1 的 `agenthost`：v1 与 v2 都注册 `AgentHost`，同时编译会触发
`Class 'AgentHost' already exists` / `Can't register singleton 'AgentHost'`。当前二进制为 v2-only。

## 3. 验收入口

```powershell
cd E:\GitHub\我的项目\godot-agent-v2-wt
D:\Dev\Python315\python.exe tests\g0_smoke.py --runs 3
```

`tests/g0_smoke.py` 只依赖 Python 标准库。每轮把 fixture 复制到临时目录，用真实编辑器插件
跑 10 项契约检查；随后单独跑无头截图与 120 帧空闲冒烟，并输出指标 JSON。

## 4. 契约结果

10 项检查全部通过：

| # | 检查 | 结果 |
|---|---|---|
| 1 | `workspace.read` 读取 `project.godot` | ok |
| 2 | `apply_patch` `dry_run` 不落盘 | `applied=false`，两个目标文件均不存在 |
| 3 | 应用创建 `player.tscn` / `player.gd` 的 patch | `applied=true` |
| 4 | 同一 patch 第二次应用 | `already_applied=true`，sha256 不变 |
| 5 | 第三方改写后应用 | `conflict`，不覆盖第三方内容 |
| 6 | `workspace.diagnostics` 解析 `player.gd` | `error_count=0` |
| 7 | `scene.query` 查询 `player.tscn` 与当前编辑场景 | `source=packed_scene` / `source=edited_scene`；当前场景未被切换 |
| 8 | `runtime.run` 命中 `ready_marker` | `ready=true` |
| 9 | 停止、退出码、进程收尸、截图 | `status=stopped`，`exit_code=0`，PID 已退出，PNG 非空且有尺寸 |
| 10 | 原生 Dock | `dock=true`，`dock_visible=true` |

### 4.1 三轮性能原始值

| 轮次 | dispatch p50/p99 (µs) | RTT p99 (µs) | capture p99 (µs) | patch p50/p99 (ms) | scene 热 p50/p99 (ms) | scene 冷 (ms) |
|---|---|---|---|---|---|---|
| 1 | 7 / 19 | 17251 | 23166 | 20.331 / 34.406 | 2.236 / 3.831 | 7.354 |
| 2 | 3 / 41 | 17746 | 23550 | 16.076 / 17.958 | 1.741 / 2.122 | 7.309 |
| 3 | 5 / 25 | 16134 | 22790 | 15.241 / 17.030 | 2.069 / 2.906 | 6.938 |

口径：

- dispatch 是 `AgentHost::call_tool` 入口到返回的纯分发耗时，不含工具执行；
- RTT 只统计 `runtime.ready/logs/quit`，**不含截图**；
- 截图 PNG 编码/落盘单列 `capture_p99_us`；
- patch 为约 1 MB 文本，计时为工具调用墙钟，不含 `flush()` 落盘；
- scene 为 30 次采样、3 次丢弃预热后的热缓存分布；冷加载单列，不混入 p50/p99。

对照预算：dispatch p50 ≤30 µs / p99 ≤150 µs、RTT p99 ≤20 ms、patch p50 ≤30 ms、
scene 热 p50 ≤5 ms / p99 ≤8 ms，全部满足。patch p99 本轮最高 34.406 ms，契约只约束 p50，
此处保留 p99 供后续退化对比。

## 5. 无头与帧

- 无头：`headless capture=unsupported`，退出码 0；未伪造截图。
- 帧：正常编辑器 `--agent-frame-smoke` 采 120 帧，`frame_samples=120`，
  `frame_overhead_p50_us=0`，`frame_overhead_max_us=1`，满足 p50 ≤20 µs / max ≤100 µs。

帧尖峰曾达到 156 µs。根因是 `_on_process_frame()` 每 30 帧无条件构建快照并刷新 Dock；
即使没有新调用也会重设标签、触发文本布局。修复为：仅在 `call_count` 变化时刷新，
且 `AgentDock::refresh()` 在快照调用数未变时直接返回。修复后空闲帧最大开销降到 1 µs。

## 6. 已知边界

- `workspace.apply_patch` 只做 `FileAccess::flush()` + 临时文件 rename；Godot 4.8 无通用
  `fsync()`，断电持久性不在 G0 保证范围。
- `scene.query` 缓存键为路径 + mtime + size，单场景强引用；`apply_patch` 成功后主动失效。
- `runtime.run` G0 只保证单实例 smoke；无头进程会继承参数，截图明确 `unsupported`。
- `--agent-frame-smoke` 是测试专用 CLI，不属于产品工具面。
- `--script` + 自定义 `SceneTree` 下 `EditorInterface.open_scene_from_path` 不生效，当前场景
  验证改用真实编辑器插件；该路径不作为产品运行方式。
- G0 未覆盖 update/delete patch、多文件部分失败回滚、`base_hashes` 全路径、警告列表稳定性、
  多字节 `offset` 对齐；这些属于 G1/G2 回归项。

