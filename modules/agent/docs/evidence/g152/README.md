# G152 父/子代理共享预算：证据

| 文件 | 内容 | 结果 |
|---|---|---|
| `g150.txt` / `g150-inner.txt` | G150 后端验收 + 2 条共享预算断言 | 15 请求、父 121 / 子 36、**53 PASS / 0 FAIL** |
| `g6.txt` / `g6-inner.txt` | G6 Workbench 回归 | **69 PASS / 0 FAIL** |
| `g149.txt` / `g149-inner.txt` | G149 多角色回归 | PASS |
| `g5.txt` / `g5-inner.txt` | G5 LLM 循环回归 | PASS |
| `g7.txt` / `g7-inner.txt` | G7 外部入口/路由/预算回归 | PASS（G136/G137/G138/G77） |
| `g72.txt` / `g72-inner.txt` | G72 审批回归 | PASS |
| `build.txt` | 编辑器构建 | EXIT=0，`Time elapsed: 00:00:16.47` |
| `check.txt` | `tools/check.py` | 121 tools / 12 capabilities / 153 Python files，OK |

关键 G150 marker：

```text
G150_PASS=parent_absorbs_child_tokens
G150_PASS=parent_budget_blocks_spawn
G150_FAILURES=0
G150_RESULT=PASS
```

G152 验证点：

- 父 `llm_state().subagent_total_tokens` 等于所有已完成子代理 `session_prompt_tokens + session_completion_tokens` 之和。
- 父会话设置 `max_session_tokens=1` 后，`llm_subagent_spawn` 返回 `precondition_failed`，message 含 `budget`。
- 恢复父预算后，后续子代理流程和 Workbench 回归不受影响。

复现：

```powershell
D:\Dev\Python315\python.exe tests\g150_subagents.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe --keep
D:\Dev\Python315\python.exe tests\g6_workbench.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe --keep
```
