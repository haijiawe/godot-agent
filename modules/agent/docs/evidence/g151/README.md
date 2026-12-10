# G151 子代理 Workbench：证据

| 文件 | 内容 | 结果 |
|---|---|---|
| `g150.txt` / `g150-inner.txt` | G150 后端验收 + Agents 页 6 条 UI 断言 | 15 请求、父 121 / 子 36、**51 PASS / 0 FAIL** |
| `g6.txt` / `g6-inner.txt` | G6 Workbench 回归 + Agents 页静态断言 | **69 PASS / 0 FAIL**、`tabs_eight` |
| `g149.txt` / `g149-inner.txt` | G149 多角色回归 | PASS |
| `g5.txt` / `g5-inner.txt` | G5 LLM 循环回归 | PASS |
| `g7.txt` / `g7-inner.txt` | G7 外部入口/路由/预算回归 | PASS（G136/G137/G138/G77 两项） |
| `g72.txt` / `g72-inner.txt` | G72 审批回归 | PASS |
| `build.txt` | 编辑器构建 | EXIT=0，`Time elapsed: 00:00:47.10` |
| `check.txt` | `tools/check.py` | 121 tools / 12 capabilities / 153 Python files，OK |

关键 G150 UI marker：

```text
G150_PASS=workbench_agents_tabs
G150_PASS=workbench_agents_controls
G150_PASS=workbench_agents_listed
G150_PASS=workbench_agents_detail
G150_PASS=workbench_agents_status
G150_PASS=workbench_agents_ui_state
G150_FAILURES=0
G150_RESULT=PASS
```

G6 marker：

```text
G6_PASS=tabs_present
G6_PASS=tabs_eight
G6_PASS=agents_controls
G6_PASS=agents_empty
G6_FAILURES=0
G6_RESULT=PASS
```

Agents 页验证点：

- Tab 顺序为 `Chat / Agents / Approvals / Resources / Tasks / Activity / Problems / Diff`。
- 空态显示“当前会话没有子代理。”，列表为 0。
- 子代理 spawn 后，列表出现 `sub-*`，详情含 `admin` 角色和任务/结果。
- 状态行显示“N 个子代理 · M 个运行中”。
- 取消按钮存在且可聚焦；运行中子代理可取消，结束后禁用。

复现：

```powershell
D:\Dev\Python315\python.exe tests\g150_subagents.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe --keep
D:\Dev\Python315\python.exe tests\g6_workbench.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe --keep
```
