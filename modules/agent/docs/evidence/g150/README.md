# G150 父/子代理：证据

| 文件 | 内容 | 结果 |
|---|---|---|
| `g150.txt` | `tests/g150_subagents.py` 驱动输出 | `G150_REQUESTS=15`、`G150_PARENT_TOOLS=121`、`G150_CHILD_READ_TOOLS=36`、`G150_RESULT=PASS` |
| `g150-inner.txt` | G150 探针内部日志 | 45 条 `G150_PASS`（含 4 次同名取消断言）、`G150_FAILURES=0` |
| `g149.txt` / `g149-inner.txt` | G149 多角色回归 | `G149_RESULT=PASS`，工具列表含 `agent_cancel/agent_list/agent_spawn/agent_wait` |
| `g5.txt` / `g5-inner.txt` | G5 引擎内 LLM 回归 | `G5_RESULT=PASS` |
| `g6.txt` / `g6-inner.txt` | G6 Workbench 回归 | `G6_RESULT=PASS` |
| `g7.txt` / `g7-inner.txt` | G7 路由/预算/外部桥回归 | `G7_RESULT=PASS`，G136/G137/G138 与 G77 两项全 PASS |
| `g72.txt` / `g72-inner.txt` | G72 审批回归 | `G72_RESULT=PASS`，48 条 `G72_PASS` |
| `build.txt` | 编辑器增量构建日志（角色预注册修复后） | `scons: done building targets.`，退出码 0，`Time elapsed: 00:00:16.09` |
| `check.txt` | `tools/check.py` | `121 tools / 12 capabilities / 153 Python files`，OK |
| `gen.txt` | `tools/gen-tool-specs.py` | `wrote engine\modules\agent\register_tools.cpp (121 tools)` |

关键 G150 marker：

```text
G150_PASS=host_present
G150_PASS=policy_loaded
G150_PASS=spawn_tool_admin_visible
G150_PASS=spawn_tool_viewer_hidden
G150_PASS=readonly_tool_capabilities
G150_PASS=readonly_hides_patch
G150_PASS=readonly_hides_spawn
G150_PASS=child_read_spawn_ok
G150_PASS=child_read_only_flag
G150_PASS=child_roles_inherited
G150_PASS=child_not_a_chat
G150_PASS=child_hidden_from_workbench_chats
G150_PASS=child_read_done
G150_PASS=child_read_text
G150_PASS=child_write_denied_text
G150_PASS=child_role_subset_denied
G150_PASS=child_unknown_role_denied
G150_PASS=child_concurrency_four_started
G150_PASS=child_concurrency_fifth_busy
G150_PASS=child_cancel_status
G150_PASS=parent_cancel_propagates
G150_PASS=parent_llm_done
G150_PASS=parent_llm_text
G150_PASS=parent_history_spawn
G150_PASS=parent_history_wait
G150_PASS=parent_child_result_visible
G150_PASS=subagents_never_persist_as_chats
G150_FAILURES=0
G150_RESULT=PASS
```

G150 驱动最终行：

```text
G150_REQUESTS=15
G150_PARENT_TOOLS=121
G150_CHILD_READ_TOOLS=36
G150_RESULT=PASS
```

mock 模型在父会话收到 121 个工具，发起 `agent_spawn` 后反复 `agent_wait`，最终回复 `parent_done_ok`；子代理看到 36 个 `.read` 工具，猜 `workspace_apply_patch` 时被宿主以 `policy_denied` 拒绝，文件未创建。初次实现曾在 `ask()` 之后才登记 `subagent_roles`，子代理首个请求退回 viewer（6 个只读工具）；验收时已改为 `ask()` 前预注册，36 才符合“继承 admin 的只读子集”。

复现：

```powershell
D:\Dev\Python315\python.exe tests\g150_subagents.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe --keep
```
