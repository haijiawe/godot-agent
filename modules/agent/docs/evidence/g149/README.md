# G149 多角色会话：证据

| 文件 | 内容 | 结果 |
|---|---|---|
| `g149.txt` | `tests/g149_team_roles.py` 驱动输出 | `G149_REQUESTS=2`、`G149_RESULT=PASS` |
| `g149-inner.txt` | G149 探针内部日志 | 72 条 `G149_PASS`，`G149_FAILURES=0` |
| `g5.txt` / `g5-inner.txt` | G5 引擎内 LLM 回归 | `G5_RESULT=PASS` |
| `g6.txt` / `g6-inner.txt` | G6 Workbench 回归 | `G6_RESULT=PASS` |
| `g7.txt` / `g7-inner.txt` | G7 路由/预算/外部桥回归 | `G7_RESULT=PASS`，G136/G137/G138 与 G77 两项全 PASS |
| `g72.txt` / `g72-inner.txt` | G72 审批回归 | `G72_RESULT=PASS`，48 条 `G72_PASS` |
| `build.txt` | 编辑器增量构建日志 | `scons: done building targets`，退出码 0，`Time elapsed: 00:00:40.91` |
| `check.txt` | `tools/check.py` | `117 tools / 12 capabilities / 152 Python files`，OK |

关键 G149 marker：

```text
G149_PASS=union_allows_read
G149_PASS=union_allows_editor_write
G149_PASS=union_deny_beats_allow
G149_PASS=union_two_roles_can_unlock
G149_PASS=unknown_role_ignored
G149_PASS=unknown_role_keeps_deny
G149_PASS=empty_roles_fall_back_to_default_read
G149_PASS=empty_roles_fall_back_to_default_write
G149_PASS=union_tool_list_has_read
G149_PASS=union_tool_list_has_editor_write
G149_PASS=union_tool_list_respects_deny
G149_PASS=set_union_dedup_order
G149_PASS=chat_meta_has_roles
G149_PASS=roles_persist_across_select
G149_PASS=set_role_resets_to_single
G149_PASS=union_call_denied
G149_PASS=deny_response_has_roles
G149_PASS=admin_union_reaches_confirmation
G149_PASS=llm_union_done
G149_PASS=llm_union_tool_closed
G149_PASS=workbench_roles_menu_present
G149_PASS=workbench_roles_menu_count
G149_PASS=workbench_menu_add_role
G149_PASS=workbench_status_union
G149_PASS=workbench_menu_shows_count
G149_PASS=workbench_menu_remove_role
G149_PASS=workbench_keep_last_role
G149_PASS=workbench_keep_last_status
G149_PASS=workbench_single_select_resets
G149_PASS=workbench_roles_menu_disabled_on_invalid
G149_PASS=workbench_status_fail_closed
G149_PASS=workbench_roles_menu_reenabled
G149_FAILURES=0
G149_RESULT=PASS
```

G149 驱动最终行：

```text
G149_REQUESTS=2 tools=[... scene_query, workspace_batch ...]
G149_RESULT=PASS
```

mock LLM 收到的 viewer+editor 并集工具面包含 `scene_query`、`workspace_batch`，不包含 `workspace_apply_patch`。mock 随后强行发起 `workspace_apply_patch`，执行层返回 `policy_denied`，文件未创建。

G148 单角色回归另见 `docs/evidence/g148/`（67 PASS / 0 FAIL）。

复现：

```powershell
D:\Dev\Python315\python.exe tests\g149_team_roles.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe --keep
```
