# 05 · G1 内核验收：会话、能力位、ABI 与确认门

> 状态：**G1 内核已实现并验收**。L1 原生单测 5 组 / 108 断言（G1 时 99，G3a 新增 ARRAY/editor_only 9 条）、L2 假服务端 32 条、L3 真机 83 条通过；G0 在 G1 代码上三轮 10/10 无退化。
> C6 游戏进程已于 2026-11-30 补齐：`tests/c6_game.py` 三档 × 20 断言，连续 3 次 3/3；真窗口危险档一次通过（§5.1）。
> specs 生成器已在 G2 建成，§6.9 保留的是 G1 当时的缺口记录。
> 验收对象：`E:\GitHub\我的项目\godot-agent-v2-wt` 工作树（分支 `v2`），引擎 `D:\godot-master\godot-master`。
> G1 验收时工具面是 G0 的 5 个产品工具；G2 增加 `workspace.search`、`workspace.diagnostics`、
> `workspace.symbols` 与 `git.checkpoint/restore`，G3a 增加 `scene.mutate` 与 `scene.open/save`，G3b 增加 `resource.query/mutate/save/release` 与 `resource.import/import_status`
> 后经 G4–G95 增至 117 个产品工具；G1 探针不再锁死绝对工具数，改为校验 12 个能力位、只读/写档/危险档的单调包含关系、两个 `probe.*` 探针存在以及 38 个既有只读工具的下界；2026-12-03 真机 83/0。`probe.*` 只在
> `--agent-contract-probe` 下注册，不是产品工具。

## 1. 本阶段交付

| 能力 | 实现位置 | 契约 |
|---|---|---|
| 会话 | `core/session.h/.cpp`、`agent_host.cpp` | 默认会话 = 启动档；`create_session(tier)` 只能降档，返回 `capped`；默认会话不可关闭 |
| 能力位 | `core/capability.h/.cpp` | 12 位；`requires[]` 必须全部满足；未授权工具不可见，直接调用 `not_visible` |
| Tool ABI | `core/tool.h/.cpp` | 参数校验带 `param/expected/got`；`requires`、`requires_confirmation`；结果带 `call_id` |
| 确认门 | `agent_host.cpp` | 一次性 token，绑定 session/tool/args sha256，TTL 60 s；篡改/复用/跨会话 `unknown_token` |
| 取消 | `CancelToken`、`cancel_session()` | 取消后新调用 `cancelled`；停止该会话启动的 runtime 子进程 |
| 超时 | `call_tool_ex(..., timeout_ms)` | 软截止；开始后超时且成功返回 `timeout` + `completed=true` + 已完成结果 |
| 写串行 | `AgentSession::write_active` | 同会话第二个写返回 `busy`；外层释放后 `write_active=false` |
| 审计 | `agent_host.cpp` 512 条环形 | `call_id/session_id/tool/args_sha256/ok/code/elapsed_ms/undo_seq/at_ms`，`get_call()` 可查 |
| 稳定错误码 | `core/errors.h` | 新增 `cancelled` / `timeout` / `busy` / `unknown_token` |

## 2. 构建证据

```powershell
cd D:\godot-master\godot-master
$env:PYTHONPATH="$env:TEMP\scons_pkg"
D:\Dev\Python315\python.exe -c "import sys; from SCons.Script import main; sys.exit(main())" `
  platform=windows target=editor accesskit=no d3d12=no `
  module_agenthost_enabled=no module_agent_enabled=yes -j6
```

结果：`%TEMP%\agent-build-30.log` 末尾 `scons: done building targets.`，耗时 14.35 s；
产出 `bin\godot.windows.editor.x86_64.exe` / `.console.exe`，版本 `4.8.beta.custom_build`。

## 2.1 L1：原生单测

`engine/modules/agent/tests/test_agent.h` 走 Godot 模块 doctest 入口（`tests=yes` + `--test`），
不建工程、不启动场景。覆盖 5 组：

| 组 | 断言重点 |
|---|---|
| 能力位 | 12 位掩码、`read_only/write/danger/full`、`intersect`、`tier_rank` |
| 可见性 | tier 上限、capability、`requires[]` 三者同时满足才可见 |
| 参数收敛 | 默认值、整数值 FLOAT → INT、范围拒绝、ARRAY_STRING 归一化、unknown/missing/type |
| token 参数摘要 | 键序无关、整数值 FLOAT 归一化、变更后摘要变化、64 位 |
| patch | CRLF 行拆分、末尾换行、unified diff 解析、空 patch/rename 拒绝 |

```powershell
cd D:\godot-master\godot-master
$env:PYTHONPATH="$env:TEMP\scons_pkg"
D:\Dev\Python315\python.exe -c "import sys; from SCons.Script import main; sys.exit(main())" `
  platform=windows target=editor accesskit=no d3d12=no `
  module_agenthost_enabled=no module_agent_enabled=yes tests=yes -j6
.\bin\godot.windows.editor.x86_64.console.exe --test --test-case="*[Agent]*"
```

结果：`%TEMP%\agent-tests-build-5.log` 构建 exit 0；
`%TEMP%\agent-tests-run-2.log` 为 `test cases: 5 | 5 passed | 0 failed`、
`assertions: 99 | 99 passed | 0 failed`、`Status: SUCCESS!`。

> `tests=yes` 会改写同一个 `bin`；跑完单测后要用不带 `tests=yes` 的命令重建正式二进制。

首轮 `agent-tests-run-1.log` 为 95/99，抓到一个真实缺陷：`INT` 参数的整数值 `FLOAT`（`2.0`）
在 `variant_matches()` 阶段被拒，根本到不了 `coerce_integer()`。已把 `INT` 收敛分支前置，
并让 `AgentHost` 的可见性、tier 截断、参数摘要复用 `tool_visible` / `effective_tier_rank` / `args_digest`。

## 3. L2：无引擎假服务端

```powershell
D:\Dev\Python315\python.exe tests\g1_contract.py
# G1 L2 PASS: 32 checks
```

`tests/g1_contract.py` 是契约参考实现，不共享 C++ 实现；它把 C1–C4、T1–T4、T6 的
能力位、确认门、串行写、取消、软超时与审计语义固定下来，供没有引擎的机器跑。
它不是“真机通过”的替代，真机证据在 §4。

## 4. L3：真机契约探针

```powershell
D:\Dev\Python315\python.exe tests\g1_smoke.py `
  --log "$env:TEMP\g1-smoke-full.log"
```

启动模式：`--headless --editor --path <临时夹具> --agent-allow-danger --agent-contract-probe`。
夹具 `tests/fixtures/g1-project`，探针 `addons/g1_probe/plugin.gd`。

连续三次结果（本机，2026-11-30）：

| 次数 | 编辑器退出 | 检查 | 失败 | 运行子进程 PID | 收尸 |
|---|---|---|---|---|---|
| 1 | 0 | 79 | 0 | 17188 | 已退出 |
| 2 | 0 | 79 | 0 | 10920 | 已退出 |
| 3 | 0 | 79 | 0 | 23668 | 已退出 |

单次约 4.4 s；驱动同时断言 `G1_FAILURES=0`、无 `G1_FAIL` 行、关键检查名齐全
（`REQUIRED_CHECKS` 26 项），不再只数总数。完整输出在 `%TEMP%\g1-smoke-stab-{1,2,3}.log`。

覆盖的断言组（下表计数是 G1 当时的 5 产品工具基线；G2 后的新计数见文首注）：

| 组 | 代表断言 |
|---|---|
| 会话 | 默认会话、tier=danger、mode=headless、12 能力位、7 工具（5 产品 + 2 探针）；`full` 会话 `capped=true`、`max_tier=3`；非法 tier `invalid_params` |
| 能力位 | 读档 3 工具、写档 5、危险档 7；读档隐藏 patch、写档隐藏 runtime；直接调用 `not_visible` + `capability` |
| `requires[]` | `probe.requires_git` 写档不可见，危险档可见且可调用 |
| 串行写 | `probe.reenter_write` 外层 `busy`，内层 `inner_code=busy`，之后 `write_active=false` |
| dry-run | 不落盘、`applied=false` |
| 确认门 | 无 token `confirmation_required`；token 格式/TTL/摘要；改 args `unknown_token` 且不消费；原 token 成功；复用 `unknown_token` 且 sha 不变；dry-run 申请 token `precondition_failed`；跨会话 `unknown_token`，原会话仍可用 |
| 参数错误 | 未知参数 `invalid_params` + `param/expected/got`；`path=123` 给 `expected=string`、`got=int` |
| 软超时 | 1 MB patch + `timeout_ms=1` 返回 `timeout`、`completed=true`、`data.result.ok=true`，文件已落盘 |
| 审计 | `get_call` 追到 tool/session/args_sha256/ok/code/elapsed_ms/undo_seq/at_ms；未知 call `not_found` |
| 会话关闭 | 普通会话可关；默认会话 `precondition_failed`；关闭后 `not_found` |
| 取消 | 取消后调用 `cancelled` + `started=false`，`call_count` 不增；runtime 会话启动 `game.tscn` 命中 `g1_ready` 后取消，run 停止、PID 消失 |

## 5. G0 回归（G1 最终代码）

```powershell
D:\Dev\Python315\python.exe tests\g0_smoke.py --runs 3
# G0 PASS: 10/10
```

| run | dispatch p50/p99 µs | RTT p99 µs | capture p99 µs | patch p50/p99 ms | scene 热 p50/p99 ms | 冷 ms |
|---|---|---|---|---|---|---|
| 1 | 4 / 14 | 16720 | 23992 | 25.293 / 29.568 | 1.814 / 2.476 | 7.317 |
| 2 | 3 / 14 | 16495 | 24078 | 23.229 / 25.929 | 1.627 / 2.205 | 6.787 |
| 3 | 3 / 14 | 16003 | 22533 | 23.387 / 25.044 | 1.633 / 1.902 | 7.041 |

附加：headless 截图 `unsupported`；120 帧空闲 p50=0 µs、max=1 µs。均在 G0 预算内。
一次在系统高负载下的单轮曾出现 scene p50=10.2 ms 的假超预算，空闲重跑 1.8 ms 通过；
本表三轮均为空闲环境结果，原始日志 `%TEMP%\g0-final-3.log`。

## 5.1 C6 游戏进程（2026-11-30 补齐）

不带 `--editor` 启动真实游戏进程，加载 `tests/fixtures/g1-project/c6_game.tscn`，由游戏内脚本
`Engine.get_singleton("AgentHost")` 驱动断言；探针不依赖编辑器插件。

```powershell
cd E:\GitHub\我的项目\godot-agent-v2-wt
D:\Dev\Python315\python.exe tests\c6_game.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe --timeout 90
```

| 档位 | 启动参数 | 产品工具 | 关键断言 | 结果 |
|---|---|---|---|---|
| 只读 | 无 | 7 | `mode=="game"`；写/危险工具与 `editor.*` 均不可见；读工具可用 | PASS |
| 写档 | `--agent-write` | 10 | 写工具可见；`runtime.run` 与 `git.*` 不可见 | PASS |
| 危险档 | `--agent-allow-danger` | 13 | `runtime.run`、`git.*` 可见；`editor.*` 仍为零 | PASS |

三档每档 20 项断言；G3b 工具面下重跑 `3/3`，日志 `%TEMP%\c6-g3b-3.log`。真窗口危险档另跑一次
`C6_RESULT=PASS`（日志 `%TEMP%\c6-game-window-1.log`）。G17 工具面下重跑为只读 12 / 写档 17 / 危险档 24 个产品工具，
`C6_RESULT=PASS`（日志 `%TEMP%\g17-reg-c6-2.out`）。

实现上同时收口两处游戏进程风险：

- `AgentHost::_mode_name()` 改为“非编辑器进程一律 `game`”；headless 只作为编辑器子态，
  所以 G1 的 headless 编辑器仍断言 `headless`，headless 游戏报 `game`；
- `scene.query` 在无 `scene_path` 时先判 `Engine::is_editor_hint()`，游戏进程返回
  `unsupported`，不再触碰 `EditorInterface`；带 `scene_path` 的 PackedScene 查询仍可用。

构建 `%TEMP%\agent-build-c6-2.log`（`BUILD_EXIT=0`，只有既有 ANGLE 依赖警告）。
回归：G1 `79/0`（`%TEMP%\g1-smoke-c6-1.log`）、G2 `103/0`（`%TEMP%\g2-smoke-c6-1.log`）。

## 6. 已知边界（不得当成已完成）

1. **超时是软截止**：`timeout_ms` 只在工具开始前/结束后判定；`workspace.apply_patch` 有取消检查点，
   没有 deadline 检查点；1 MB patch 的验收就是“执行后超时但结果成功、副作用如实报告”。
2. **60 s TTL 未真实等待**：只验证 TTL 字段、篡改、复用、跨会话；未做 sleep 60 s 的过期测试。
3. **legacy 布尔确认仍在**：`call_tool(..., confirm=true)` 不经过 token，为 G0 兼容保留；
   新产品路径应使用 `request_confirmation` + `call_tool_ex(confirm_token)`。是否废弃尚未拍板。
4. **取消只测“调用前”**：同步主线程没有自然的“执行中取消”入口；未构造在 patch 原子替换期间取消的用例。
   已验证取消后不再派发、`call_count` 不增、runtime 子进程被停止。
5. **关闭会话不立即清 token**：已签发未使用的 token 依赖下一次请求的 `_prune_confirmations()` 清理。
6. **探针工具不是产品面**：`probe.requires_git` / `probe.reenter_write` 只在 `--agent-contract-probe` 注册；
   生产启动不出现。`requires[]` 与 `busy` 的验收依赖它们，需在后续用真实工具替代或保留为测试入口。
7. ~~**C6 游戏模式未在 G1 套件覆盖**~~ → 已补齐：`tests/c6_game.py` 在真实游戏进程跑
   只读/写档/危险档三档，断言 `editor.*` 不可见且不崩溃（§5.1）。
8. ~~**`session.mode` 只断言 headless**~~ → 已补齐：headless 编辑器仍为 `headless`；
   无 `--editor` 的游戏进程（含 `--headless`）为 `game`，见 §5.1。
9. **G1 当时没有 specs 生成器**：`docs/03` 说 G1 建立后生效；G2 已建
   `specs/tools/*.toml` + `tools/gen-tool-specs.py`，工具元数据以生成器为准。
10. **`get_session()` 不返回 `capped`**：只有 `create_session()` 返回；权威字段是 `max_tier`。
11. **patch 的 update/delete、`base_hashes`、批量冲突、W6 回滚与 Git 检查点已由 G2 覆盖**：见 [06-g2-patch-acceptance.md](06-g2-patch-acceptance.md)；
    搜索、诊断、CodeService 符号索引与 Git 切片已实现并验收（103 项 G2 真机）。
12. **L1 只覆盖纯逻辑层**：`PathSandbox::init()` 依赖 `ProjectSettings`/`OS`，未在 doctest 中构造；
    路径逃逸仍以 L2/L3 与 `workspace.read` 真机用例为准。

## 7. 下一步（G2）

1. ~~建 L1 原生单测入口（至少参数收敛、能力位、token 摘要、tier 截断）~~ → 已完成：`engine/modules/agent/tests/test_agent.h`，5 组 / 108 断言；
2. **patch 边界已补**：update/delete、`base_hashes`、批量原子性、幂等重放、W6 回滚见 [06-g2-patch-acceptance.md](06-g2-patch-acceptance.md)；
3. ~~建 `specs/` 与工具契约生成器~~ → 已完成；
4. ~~实现 `workspace.search`~~ → 已完成（text/regex/symbol、过滤、上下文、游标分页）；
5. 决定 legacy `confirm=true` 的去留，并补“执行中取消”的可测入口；
6. ~~进入 CodeService、Git checkpoint/restore~~ → Git checkpoint/restore 与 CodeService
   `workspace.symbols` 均已完成；G2 工作区切片 103 项真机通过。


