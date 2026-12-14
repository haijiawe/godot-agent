# 311 · 团队汇报看得见：预览指路、全文字段与两条本地化断言

## 1. 子代理的汇报被当成"没干活"

### 现象

`g296_team_game` 的 smoke 段（只读勘察，两个 qa 成员）跑完后，主代理的总结里有这么一句：

> `sub-2`（qa，只读，4 步预算）勘察 res:// 目录与 project.godot……因为 `sub-1` 的汇报正文过长，在我这里被截断，只看到预览。

翻 chat store 的 `team.tasks`：`sub-1` 的汇报 **6013 字符**，`sub-2` 是主代理自己重派产生的 2303 字符。也就是说成员把活干完了，主代理只看到一个 420 字符的省略号，于是又派一遍。

### 根因

两处截断，都没有说明去哪拿全文：

1. 运行时快照 `team_history[].result` 截到 420 字符（`agent_host.cpp` 的 ambient 段）——主代理每轮看到的就是这个预览。
2. `agent.team action=status` 的列表里 `text` 截到 4000 字符——`sub-1` 的 6013 字符到这里也拿不全。

真正不截断的只有 `agent.wait`（`llm_subagent_wait` 直接回 `assistant_text`），但没有任何地方告诉模型这件事。

### 修法

- 快照预览在截断时追加一句指路：`（以上为预览，完整汇报共 6013 字符：用 agent.team action=status child_id=sub-1 读全文）`，并带上 `child_id` 字段。
- `agent.team action=status` 的成员条目新增 `text_chars`；超过 4000 字符时置 `text_truncated=true` 并给 `text_full_via="agent.wait child_id=sub-1"`。

两处都用 `agent_prompt_is_chinese()` 走中英双语（`agent_prompt()` 只收 `const char *`，运行时拼串用不了它，这一点在编译期就报错了，记在 `agent_host.cpp` 的调用点）。

## 2. g164 / g271 断言写死了中文

两条断言检查"编辑器重启导致任务中断"的告警里有没有 `"重启"`：

```gdscript
_check(String(task.get("error", "")).contains("重启"), "phase3_error_reason", task)
```

隔离跑（`run_all.py` 用独立 APPDATA）时 `TranslationServer` 的 tool locale 是 `en`，落盘文本是 `The editor restarted and the task was interrupted; auto-resume is off.`，于是两项稳定红——断言测的是语言，不是语义。改成中英任一命中：

```gdscript
_check(error_text.contains("重启") or error_text.to_lower().contains("restart"), "phase3_error_reason", task)
```

`g164_persistent_team`、`g271_nested_edge` 复跑转绿。

## 3. g296 的结论要改：不是拿不到写工具，是没授权写

上一版（310）留的假设是"子代理工具面只有 router 面 + `tool_search`，小模型想不起来先搜"。这一轮读代码后否掉了：`V2Engine` 启动时总带 `--agent-allow-danger`，`AgentHost::list_tools_for_roles()` 在 full access 下直接返回会话可见的全部工具（173 个），子代理并不会被收窄成 10 个。

真实现场（本轮 g296 team brief，62 步 / 50 次工具调用）：

```
CHILD_TOOLS sub-1 workspace.read,workspace.read,workspace.read,workspace.read,workspace.read,playbook.list
CHILD_TOOLS sub-2 workspace.read
```

子代理全程**只调只读工具、零写调用、零审批请求**；主代理自己也没有一次写调用。brief 里写明"派开发岗要 `write=true` + `write_tools`"，主代理没照做。所以空产出的直接原因是**派工时没有授权写**，工具面不是瓶颈。

待办（未实施，未验证）：只读子代理的 system prompt 补一句"任务需要写而你只读时，明确请求负责人以 `write=true` 重派，不要用只读结果冒充完成"；以及派工时若是写类岗位而 `write=false`，回包里加一条显著提醒。这两条都需要拿 g296 真跑对照才敢提交，本轮只记录。

## 4. 新发现：g165 稳定红

`g165_team_queue` 的 phase2（编辑器重启后自动续跑队列）稳定失败：

```
G165_FAIL=phase2_all_six_done
G165_FAIL=phase2_history_all_done [{"child_id":"sub-2","display_task":"G165_TASK_6 检查补丁与文档约定","attempts":2,"elapsed_ms":20001,"error":"subagent exceeded 20000 ms"}]
G165_FAIL=phase2_ui_history "已派出 2 · 运行 0 · 排队 0 · 历史记录 6 项 · 自动续跑启用"
```

`attempts=2` 说明重试一次还是 20 秒超时；mock 端点每请求只延迟 1.2 秒、`ThreadingHTTPServer` 不会串行阻塞，所以不是 mock 慢。恢复出来的那个成员在 20 秒内没有完成一次两步任务，怀疑是重启恢复路径里 LLM 会话就绪时序问题，未定论。单独复跑两次结果一致，不是偶发。

## 5. 证据

```
g164_persistent_team PASS 46.5s
g271_nested_edge      PASS 18.5s
g150/g167/g269        PASS（团队工具面回归）
tools/check.py        OK（173 工具 / 25 岗 / 13 playbook / 277 py）
```