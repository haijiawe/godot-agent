# G158 证据

全部来自本机真引擎（`D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe`），不是模拟输出。

| 文件 | 内容 |
|---|---|
| `build.txt` | 最终构建日志，`BUILD_EXIT=0` |
| `check.txt` | `tools/check.py`：123 tools / 12 capabilities / 156 Python 文件，`checks: OK` |
| `gen.txt` | `tools/gen-tool-specs.py --check`：`tool-contracts: OK` |
| `run.txt` | `tests/g157_team_agents.py --keep` 驱动输出：53 项检查、mock 请求数 2 |
| `g157-output.txt` | G158 真机探针完整日志：`G157_RESULT=PASS`、`G157_FAILURES=0`，含实时卡片与报告断言 |
| `g6.txt` | G6 Workbench 回归：`G6_RESULT=PASS` |
| `g148.txt` | G148 团队策略回归：`G148_RESULT=PASS` |
| `g149.txt` | G149 多角色回归：`G149_RESULT=PASS` |
| `g150.txt` | G150 子代理回归：17 请求 / 父 123 / 子 36 / `G150_RESULT=PASS` |
| `g154.txt` | G154 角色包回归：pack 83 + merge 88 / 退出码 0 |
| `g155.txt` | G155 引擎团队回归：45 项 / 退出码 0 |
| `workbench-team.png` | 实时团队卡片 headful 截图：`引擎核心`、`渲染` 显示“完成”，底部只剩“汇总报告” |
| `workbench-report.png` | 汇总报告阅读模式 headful 截图：标题、团队、负责人、成员统计、`结论与证据`，顶部对齐 |
| `workbench-chat.png` | 中文对话页 headful 截图 |

复现：

```powershell
cd E:\GitHub\我的项目\godot-agent-v2-wt
D:\Dev\Python315\python.exe tools\gen-tool-specs.py --check
D:\Dev\Python315\python.exe tools\check.py
D:\Dev\Python315\python.exe tests\g157_team_agents.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe --keep
```

截图命令（headful，需要 mock endpoint 让两名成员真实完成；`--g157-shot-team` 先返回成员卡片，`--g157-shot-report` 再打开报告）：

```powershell
D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe `
  --editor --path <g158-team 临时副本> --agent-allow-danger `
  --g157-endpoint=<mock endpoint> `
  --g157-shot-chat=E:\GitHub\我的项目\godot-agent-v2-wt\docs\evidence\g158\workbench-chat.png `
  --g157-shot-team=E:\GitHub\我的项目\godot-agent-v2-wt\docs\evidence\g158\workbench-team.png `
  --g157-shot-report=E:\GitHub\我的项目\godot-agent-v2-wt\docs\evidence\g158\workbench-report.png
```

注：headless 下 `process_frame` 很慢，探针用 `host.llm_set_roles(...)` 触发一次真实 dock 刷新，等待 4 帧后断言；真实编辑器由 30 帧轮询自动刷新。
