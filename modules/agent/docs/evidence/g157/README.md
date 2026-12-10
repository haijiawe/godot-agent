# G157 证据

全部来自本机真引擎（`D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe`），不是模拟输出。

| 文件 | 内容 |
|---|---|
| `build.txt` | 最终构建日志，`BUILD_EXIT=0` |
| `check.txt` | `tools/check.py`：123 tools / 12 capabilities / 156 Python 文件 |
| `gen.txt` | `tools/gen-tool-specs.py --check`：无漂移 |
| `run.txt` | `tests/g157_team_agents.py --keep` 驱动输出：45 项检查、mock 请求数 2 |
| `g157-output.txt` | G157 真机探针完整日志：`G157_RESULT=PASS`、`G157_FAILURES=0` |
| `g155.txt` | G155 回归：45 REQUIRED / 129 PASS / 0 FAIL |
| `g6.txt` | G6 Workbench 回归：PASS |
| `g148.txt` | G148 团队策略回归：PASS |
| `g149.txt` | G149 多角色回归：PASS |
| `g150.txt` | G150 子代理回归：17 请求 / 父 123 / 子 36 / PASS |
| `g154.txt` | G154 角色包回归：pack 83 + merge 88 / PASS |
| `workbench-chat.png` | 中文对话页 headful 截图，`ERROR=0` |
| `workbench-team.png` | 中文团队页 headful 截图：4×2 成员卡片（负责人高亮）+ 组队提示，`ERROR=0` |

复现：

```powershell
cd E:\GitHub\我的项目\godot-agent-v2-wt
D:\Dev\Python315\python.exe tools\check.py
D:\Dev\Python315\python.exe tests\g157_team_agents.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe --keep
D:\Dev\Python315\python.exe tests\g155_engine_team.py --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe
D:\Dev\Python315\python.exe tests\g6_workbench.py --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe
```

截图命令（headful，两条分开跑，避免同一进程连续切 Tab 时 `frame_post_draw` 不触发）：

```powershell
D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe `
  --editor --path <g157-team 临时副本> --agent-allow-danger `
  --g157-shot-chat=E:\GitHub\我的项目\godot-agent-v2-wt\docs\evidence\g157\workbench-chat.png
D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe `
  --editor --path <g157-team 临时副本> --agent-allow-danger `
  --g157-shot-team=E:\GitHub\我的项目\godot-agent-v2-wt\docs\evidence\g157\workbench-team.png
```

注：`run.txt` 只保留驱动脚本的标准输出；45 项逐条 PASS、`G157_MOCK_REQUESTS=2` 与最终 `G157_RESULT` 在 `g157-output.txt`/驱动输出中。
