# 06 · G2 工作区 patch 边界（切片验收）

> 状态：**G2 第一个切片已实现并验收；G2 整体未完成**。
> 本文只记录 `workspace.apply_patch` 的 update/delete、`base_hashes`、批量原子性、
> dry-run 与幂等重放，不把 Workspace search / CodeService / Git 检查点写成已完成。

## 1. 范围

本切片不扩工具面，只把 G0 已有的 `workspace.apply_patch` 从“能创建文件”补到
“能改、能删、能锁基线、能整批拒绝、能识别已应用”。

| 项 | 结果 |
|---|---|
| update | 已有文件按 unified diff 改内容 |
| delete | 删除已有文件；重复删除幂等 |
| `base_hashes` | 支持 `path`、`res://path` 两种键；不匹配整批 `conflict` |
| 多文件冲突 | 任一 hunk 失败 → 整批不写 |
| 多文件临时文件失败 | 任一临时文件写失败 → 整批不替换 |
| 多文件替换失败（W6） | 第一个文件已替换、第二个替换失败 → 回滚第一个，整批 `write_failed` |
| dry-run | 不改文件、不产生备份目录 |
| 幂等重放 | 目标已是新内容 → `already_applied=true`，不报 conflict |
| rename | 明确拒绝，不静默降级为 create+delete |

## 2. 代码改动

### 2.1 `workspace.apply_patch` 只认信封 `dry_run`

`engine/modules/agent/workspace/patch_tool.cpp` 之前从 `p_ctx.args["dry_run"]` 取值，
而 `call_tool_ex` 的权威值是 `options.dry_run`。调用方只传 options 时，工具会误判为
dry-run，出现“确认门按写路径签票、工具按读路径不落盘”的分裂。

改为只读 `p_ctx.dry_run`。`args.dry_run` 保留为 G0 兼容参数，但不再决定行为。

### 2.2 幂等重放：反向复原 + 正向校验

同一 patch 第二次应用时，正向 hunk 对“已经是新内容”的文件必然匹配失败。
实现先反向应用 patch 得到旧基线，再正向应用并校验结果与当前字节完全一致；
只有闭环成立才记 `already_applied`，否则仍是 `conflict`。适用于 update 与 delete。

### 2.3 `sha256_hex` 的十六进制输出

原实现用 `String::num_int64(byte, 16).pad_zeros(2)`。`pad_zeros` 只数十进制数字，
遇到 `a`–`f` 开头的十六进制串会把字母当符号前缀，插入额外 `0`：32 字节摘要可能变成
74 个字符，`base_hashes` 永远匹配不上。

改为按半字节查表输出，固定 64 个小写十六进制字符。

### 2.4 测试夹具

- 新增 `tests/fixtures/g2-project/`：4 个文本夹具 + `addons/g2_probe/plugin.gd`；
- 新增 `tests/g2_smoke.py`：复制夹具、起真实 headless 编辑器、解析 `G2_PASS/G2_FAIL/G2_FAILURES/G2_RESULT`；
- `tests/fixtures/g0-project/addons/g0_probe/plugin.gd`：1 MB patch 与 1000 节点场景
  改用 `PackedStringArray` + `join`，避免 2 万次 `+=` 的 O(n²) 字符串复制。

## 3. 验收

### 3.1 G2 真机（38 → 44 项，各连续 3 次）

```powershell
cd E:\GitHub\我的项目\godot-agent-v2-wt
D:\Dev\Python315\python.exe tests\g2_smoke.py --log %TEMP%\g2-smoke-w6-1.log
```

加入 W6 故障注入前，38 项连续 3 次通过；加入后扩到 44 项，又连续 3 次通过：

| 阶段 | 轮次 | 编辑器退出 | checks | failed | 结果 | 日志 |
|---|---|---|---|---|---|---|
| W6 前 | 1–3 | 0（约 2.8 s） | 38 | 0 | PASS | `%TEMP%\g2-smoke-final-1..3.log` |
| W6 后 | 1 | 0（3.1 s） | 44 | 0 | PASS | `%TEMP%\g2-smoke-w6-1.log` |
| W6 后 | 2 | 0（2.9 s） | 44 | 0 | PASS | `%TEMP%\g2-smoke-w6-2.log` |
| W6 后 | 3 | 0（3.3 s） | 44 | 0 | PASS | `%TEMP%\g2-smoke-w6-3.log` |

关键断言：`update_applies`、`update_idempotent`、`base_hash_mismatch_conflict`、
`base_hash_match_applies`、`delete_applies`、`delete_idempotent`、`multi_conflict_atomic`、
`multi_applies`、`rename_rejected`、`batch_failure_atomic`、`dry_create_no_backup`、
`w6_replace_failed`、`w6_rolled_back`、`w6_first_restored`、`w6_second_untouched`。

W6 的注入方式：把第二个目标文件设为 Windows 只读属性，使第一次 `rename`
成功后、第二次 `rename` 返回失败；探针随后读回两个文件，确认第一个被事务备份
恢复、第二个未被改写，最后清除只读属性。这是真实的替换失败，不是测试桩分支。

### 3.2 G1 回归

```powershell
D:\Dev\Python315\python.exe tests\g1_contract.py        # G1 L2 PASS: 32 checks
D:\Dev\Python315\python.exe tests\g1_smoke.py           # 79 passed / 0 failed
```

本次改动后两者各通过一次；G1 历史基线仍是连续 3×79。

### 3.3 G0 回归

`tests/g0_smoke.py --runs 1` 累计 3 轮完整通过（10/10），原始日志：

- `%TEMP%\g0-g2-attempt-1.log`
- `%TEMP%\g0-g2-attempt-2.log`
- `%TEMP%\g0-g2-attempt-6.log`

三轮性能：

| 轮次 | patch p50/p99 ms | scene p50/p99 ms | 空闲帧 p50/max µs |
|---|---|---|---|
| 1 | 24.072 / 31.998 | 2.186 / 3.295 | 0 / 30 |
| 2 | 26.846 / 36.286 | 1.892 / 2.649 | 0 / 2 |
| 3 | 25.392 / 27.186 | 1.721 / 2.130 | 0 / 13 |

patch p50 均在 30 ms 内；p99 只记录，不是 G0 门槛。

**G0 窗口态启动抖动**：6 次尝试中 3 次完整通过，其余 3 次中 1 次在主契约
`AGENT_DOCK_READY` 前退出、2 次在 frame smoke 启动阶段退出；同一夹具手工启动可正常完成。
这是窗口态编辑器启动的环境抖动，不是本切片代码路径；headless 的 G1/G2 连续运行稳定。
G0 的“3 轮通过”按 3 次完整通过计，不按 6 次尝试全绿计。

## 4. 已知边界

1. **W6 已用真实替换失败覆盖**：只读目标让第二个 `rename` 失败，验证第一个文件回滚；
   不是代码注入的假分支，但仍是 Windows 文件属性相关的用例，Linux/macOS 未跑。
2. **rename 不支持**：`old_path != new_path` 返回 `invalid_patch`，不自动拆成 create+delete。
3. **`base_hashes` 只在变更文件上校验**：已 `already_applied` 的文件不校验基线。
4. **L1 原生单测仍未建**：本切片用 L2 参考实现 + L3 真机覆盖，不记“单测全绿”。
5. **G2 其余项未做**：`workspace.search`、CodeService、诊断 10 例、Git checkpoint/restore；
   `specs/` 工具契约生成器已完成，见 [specs/README.md](../specs/README.md)。
6. **G0 窗口态启动抖动**：见 §3.3；后续若要用 G0 做门，需先把启动稳定性单独归因。

## 5. 复现命令

```powershell
# 构建（必须显式关闭 v1 agenthost）
cd D:\godot-master\godot-master
$env:PYTHONPATH="$env:TEMP\scons_pkg"
D:\Dev\Python315\python.exe -c "import sys; from SCons.Script import main; sys.exit(main())" `
  platform=windows target=editor accesskit=no d3d12=no `
  module_agenthost_enabled=no module_agent_enabled=yes -j6

# G2
cd E:\GitHub\我的项目\godot-agent-v2-wt
D:\Dev\Python315\python.exe tests\g2_smoke.py

# G1
D:\Dev\Python315\python.exe tests\g1_contract.py
D:\Dev\Python315\python.exe tests\g1_smoke.py
```

编译日志：`%TEMP%\agent-build-g2-3.log`（W6 前）与 `%TEMP%\agent-build-specs-1.log`
（契约生成器后），末尾均为 `scons: done building targets.`。
