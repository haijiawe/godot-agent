# G159 证据

G159 是“团队成员受控写入 + 父代理逐次审批”。所有日志来自本机 `D:\godot-master\godot-master` 的 Windows 编辑器构建，运行目录是临时复制的 `tests/fixtures/g159-write-team` 工程。

G160 在同一测试驱动上增加了 Workbench 人工批准/拒绝链路，当前文件会输出 91 项 / 16 次 mock 请求；本目录保留 G159 当时的 74 项 / 12 次请求证据，G160 的新证据见 `docs/evidence/g160/`。

构建必须显式带 `module_agenthost_enabled=no`：构建树里残留的 v1 `modules/agenthost` 会和 v2 `modules/agent` 同时注册 `AgentHost`，旧 dock 抢占右侧面板，截图会变成 v1 面板。`build.txt` 是去掉 v1 模块后的最终构建日志，末行 `BUILD_EXIT=0`。

## 结果

| 文件 | 内容 | 关键结果 |
|---|---|---|
| `build.txt` | 最终增量构建 | `BUILD_EXIT=0`，链接 `godot.windows.editor.x86_64.console.exe` |
| `check.txt` | `tools/check.py` | `123 tools / 12 capabilities / 157 Python files`，`checks: OK` |
| `gen-check.txt` | `tools/gen-tool-specs.py --check` | `tool-contracts: OK (123 tools, 12 capabilities)` |
| `run.txt` | G159 驱动 stdout | `G159_CHECKS=74`、`G159_MOCK_REQUESTS=12` |
| `g159-output.txt` | G159 探针完整 stdout | `G159_FAILURES=0`、`G159_RESULT=PASS` |
| `g157-run.txt` / `g157-output.txt` | G157 团队回归 | `G157_CHECKS=53`、`G157_FAILURES=0`、`G157_RESULT=PASS` |
| `g6.txt` | Workbench 回归 | `G6_RESULT=PASS` |
| `g150.txt` | 只读子代理回归 | 16 请求 / 父 123 / 子 36，`G150_RESULT=PASS` |
| `g148.txt` | 团队策略回归 | `G148_RESULT=PASS` |
| `g149.txt` | 多角色回归 | `G149_RESULT=PASS` |
| `g154.txt` | 内置角色包回归 | pack 83 + merge 88 项 |
| `g155.txt` | 引擎团队与构建回归 | 45 项，连续两次重跑通过；同时修复复用 job id 时读到上次 `exit.txt` 的陈旧状态 |

## 截图

`workbench-write-approval.png`：批准前，团队页显示“引擎核心 / 等待批准 · workspace.batch”，状态行为“团队成员 · 已派出 1 名成员 · 1 名运行中 · 1 个写入等待批准 · 结果只在负责人会话内可见”。

`workbench-write-report.png`：全部子代理完成后，汇总报告显示“成员：6 人 · 运行中 0 · 完成 6 · 失败 0 · 已取消 0 · 待批准写入 0”，成员行显示“【引擎核心】写权限 · 完成”，并带 `g159_write_report`。

## 复跑

```powershell
D:\Dev\Python315\python.exe tests\g159_write_team.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe --keep

D:\Dev\Python315\python.exe tests\g157_team_agents.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe --keep
```

截图需要真编辑器窗口，不能加 `--headless`：

```powershell
D:\Dev\Python315\python.exe tests\g159_write_team.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe `
  --headful `
  --shot-team docs\evidence\g159\workbench-write-approval.png

D:\Dev\Python315\python.exe tests\g159_write_team.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe `
  --headful `
  --shot-report docs\evidence\g159\workbench-write-report.png
```
