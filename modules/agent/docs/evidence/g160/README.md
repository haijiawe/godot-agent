# G160 证据：团队写入的人工接管

所有日志来自本机 `D:\godot-master\godot-master` 的 v2-only Windows 编辑器构建（`module_agenthost_enabled=no`），运行目录是临时复制的 `tests/fixtures/g159-write-team` 工程。

## 结果

| 文件 | 内容 | 关键结果 |
|---|---|---|
| `build.txt` | 最终增量构建 | `BUILD_EXIT=0` |
| `check.txt` | `tools/check.py` | `123 tools / 12 capabilities / 157 Python files`，`checks: OK` |
| `gen-check.txt` | `tools/gen-tool-specs.py --check` | `tool-contracts: OK (123 tools, 12 capabilities)` |
| `run.txt` | G159/G160 驱动 stdout | `G159_CHECKS=91`、`G159_MOCK_REQUESTS=16` |
| `g160-output.txt` | G159/G160 探针完整 stdout | `G159_FAILURES=0`、`G159_RESULT=PASS` |
| `g6.txt` | Workbench 回归 | `G6_RESULT=PASS` |
| `g148.txt` | 团队策略回归 | `G148_RESULT=PASS` |
| `g149.txt` | 多角色回归 | `G149_RESULT=PASS` |
| `g150.txt` | 只读子代理回归 | 16 请求 / 父 123 / 子 36，`G150_RESULT=PASS` |
| `g154.txt` | 内置角色包回归 | pack 83 + merge 88 |
| `g155.txt` | 引擎团队与构建回归 | 45 项 |
| `g157.txt` | 团队回归 | `G157_CHECKS=53` |

## 新增断言

- `human_bar_visible` / `human_bar_text`：团队页待批条可见，文本包含“写入待批”。
- `human_approve_button`：`TeamWriteApprove` 存在。
- `human_child_done` / `human_file_content` / `human_approved_count` / `human_approval_actor`：真机触发 `pressed` 后文件为 `g159-ok`，`writes_approved=1`，`last_approval_actor="user"`。
- `human_reject_*`：真机触发拒绝后文件不存在、`writes_rejected=1`、`last_approval_actor="user"`。

## 截图

`workbench-human-approval.png`：团队页显示“写入待批：引擎核心 · workspace.batch（调用 …）”，下方“批准写入 / 拒绝写入”。

`workbench-team-report.png`：最终汇总报告，成员 8 人、完成 8、失败 0、待批准写入 0。

## 复跑

```powershell
D:\Dev\Python315\python.exe tests\g159_write_team.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe --keep

D:\Dev\Python315\python.exe tests\g157_team_agents.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe --keep

D:\Dev\Python315\python.exe tests\g159_write_team.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe `
  --headful --shot-team docs\evidence\g160\workbench-human-approval.png

D:\Dev\Python315\python.exe tests\g159_write_team.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe `
  --headful --shot-report docs\evidence\g160\workbench-team-report.png
```
