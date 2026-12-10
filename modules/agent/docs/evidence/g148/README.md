# G148 团队策略：证据

| 文件 | 内容 | 结果 |
|---|---|---|
| `g148.txt` | `tests/g148_team_policy.py` 驱动输出 | `G148_REQUESTS=2`、`G148_RESULT=PASS` |
| `g148-inner.txt` | G148 探针内部日志 | 67 条 `G148_PASS`，`G148_FAILURES=0` |
| `g5.txt` | G5 引擎内 LLM 回归 | `G5_RESULT=PASS` |
| `g6.txt` | G6 Workbench 回归 | `G6_RESULT=PASS` |
| `g7.txt` | G7 路由/预算/外部桥回归 | `G7_RESULT=PASS`，G77 两项与 G136/G137/G138 全 PASS |
| `g72.txt` | G72 审批回归驱动输出 | `G72_RESULT=PASS` |
| `g72-inner.txt` | G72 探针内部日志 | 48 条 `G72_PASS`，`G72_FAILURES=0` |
| `build.txt` | 编辑器构建日志 | `scons: done building targets`，命令退出码 0，`Time elapsed: 00:01:46.61` |
| `check.txt` | `tools/check.py` | `117 tools / 12 capabilities / 151 Python files`，OK |

关键 G148 marker：

```text
G148_PASS=host_present
G148_PASS=policy_loaded
G148_PASS=policy_valid
G148_PASS=policy_default_viewer
G148_PASS=policy_role_count
G148_PASS=policy_path
G148_PASS=new_chat_uses_default_role
G148_PASS=llm_state_role
G148_PASS=llm_state_policy_loaded
G148_PASS=viewer_allows_read
G148_PASS=viewer_denies_write
G148_PASS=deny_beats_allow
G148_PASS=editor_allows_other_write
G148_PASS=admin_allows_write
G148_PASS=unknown_role_falls_back_to_default
G148_PASS=viewer_tool_list_has_read
G148_PASS=viewer_tool_list_hides_write
G148_PASS=admin_tool_list_has_write
G148_PASS=editor_tool_list_respects_deny
G148_PASS=editor_tool_list_has_other_write
G148_PASS=admin_has_more_tools
G148_PASS=llm_ask_ok
G148_PASS=llm_policy_done
G148_PASS=llm_policy_text
G148_PASS=llm_policy_no_file
G148_PASS=llm_policy_tool_closed
G148_PASS=viewer_call_denied
G148_PASS=viewer_call_no_file
G148_PASS=set_editor_ok
G148_PASS=set_editor_role
G148_PASS=editor_deny_call
G148_PASS=set_admin_ok
G148_PASS=admin_call_reaches_confirmation
G148_PASS=admin_no_confirmation_no_file
G148_PASS=invalid_role_rejected
G148_PASS=new_chat_ok
G148_PASS=new_chat_state_role
G148_PASS=new_chat_default_role
G148_PASS=chat_role_persists
G148_PASS=selected_chat_state_role
G148_PASS=default_role_hides_write_fast_path
G148_PASS=default_role_keeps_read_fast_path
G148_PASS=default_session_denied
G148_PASS=invalid_policy_reload_not_ok
G148_PASS=invalid_policy_code
G148_PASS=invalid_policy_not_valid
G148_PASS=invalid_policy_fails_closed
G148_PASS=invalid_policy_blocks_read
G148_PASS=policy_restore_ok
G148_PASS=policy_restore_valid
G148_PASS=policy_restore_allows_read
G148_PASS=ui_reload_ok
G148_PASS=ui_reload_code
G148_PASS=workbench_role_select_present
G148_PASS=workbench_role_select_count
G148_PASS=workbench_role_viewer_item
G148_PASS=workbench_role_editor_item
G148_PASS=workbench_role_selected_active
G148_PASS=workbench_role_switch
G148_PASS=workbench_role_status_present
G148_FAILURES=0
G148_RESULT=PASS
```

G148 驱动最终行：

```text
G148_REQUESTS=2 tools=['editor_view', 'resource_query', 'scene_query', 'workspace_diagnostics', 'workspace_read', 'workspace_search', 'workspace_symbols']
G148_RESULT=PASS
```

`tools` 是 mock LLM 实际收到的工具 schema 列表；viewer 角色的 7 个只读工具里没有 `workspace_apply_patch`。mock 随后强行发起 `workspace_apply_patch`，执行层返回 `policy_denied`，文件未创建。

复现：

```powershell
D:\Dev\Python315\python.exe tests\g148_team_policy.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe --keep
```
