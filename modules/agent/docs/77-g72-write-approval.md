# G72：原生 Workbench 写路径与人工批准

> 解决的问题：以前原生 Workbench 默认只读；即使启动时给了 `--agent-write`，
> LLM 遇到 `confirmation_required` 也只把失败喂回模型，模型拿不到确认令牌，
> 写工具在聊天里实际上走不通。

## 1. 交付

| 层 | 变化 |
|---|---|
| 后端 | `AgentHost::set_host_tier(tier)`：本次编辑器进程内切换 `read-only/write/danger`，默认会话同步能力位；已有会话只降不升 |
| 后端 | `AgentHost::llm_approve(approve, reason)`：LLM 工具轮次可暂停、批准或拒绝 |
| LLM | 工具返回 `confirmation_required` 时进入 `waiting_approval`；无令牌时内部调用 `request_confirmation` 取一次性令牌；批准后带 `confirm_token` 重试 |
| LLM | 拒绝时写入 `rejected_by_user` 工具消息并继续后续 tool_call；取消时补齐未执行调用的 `cancelled` 工具消息，保证下一次请求的消息序列完整 |
| 前端 | Chat 页新增 `ApprovalRow`：工具名 + 参数摘要 + 允许/拒绝；等待批准时禁用发送、保留取消 |
| 前端 | 设置页新增“本次编辑器 Agent 权限”，不落项目、不跨启动 |

## 2. 状态机

```text
ask()
  -> streaming
  -> tool_calls
       -> executing
            -> 工具成功/失败 -> 下一条 tool_call
            -> confirmation_required -> waiting_approval
                 -> approve(true)  -> executing(带令牌重试)
                 -> approve(false) -> 写 rejected_by_user -> 下一条
                 -> cancel()       -> 写 cancelled -> idle
       -> 全部完成 -> 下一步请求 / done
```

不变量：

- `waiting_approval` 期间不执行待批准工具，不产生文件/场景副作用。
- 批准令牌单次使用、绑定会话与参数摘要；参数变化回 `unknown_token`。
- 拒绝后模型能看到失败原因并继续对话，而不是整轮中断。
- 取消后 assistant 消息里的每个 `tool_call` 都有对应 tool 消息，不留下悬空调用。

## 3. 验收

| 项 | 结果 |
|---|---|
| 构建 | `%TEMP%\v2-g73-build-7.log`，EXIT=0（G73 构建包含 G72） |
| G72 真机 | `tests/g72_approval.py`：`G72_RESULT=PASS`，20 个关键断言；日志 `%TEMP%\g72-approval-etf3g6q9\g72.log` |
| G5 回归 | `G5_RESULT=PASS`（只读工具链不受影响） |
| G6 回归 | `G6_RESULT=PASS`（Workbench 既有五页与聊天/Diff 不受影响，含批准栏/权限下拉） |

G72 驱动覆盖：

- `set_host_tier("read-only")` 后 `workspace.apply_patch` 不可见；
- `set_host_tier("write")` 后可见；
- 模型请求 `workspace_apply_patch` 后进入 `waiting_approval`；
- 批准前文件不存在；
- `llm_approve(true)` 后文件内容为 `G72_APPROVED`，模型收到 `approved_ok`；
- 拒绝任务不写 `g72_rejected.txt`，模型收到 `rejected_ok`；
- 拒绝不是错误状态（`last_error` 为空）；
- 取消任务不写 `g72_cancelled.txt`，phase 回 `idle`，history 里补出 `cancelled` tool 消息。

## 4. 边界

- 权限切换只在编辑器进程内有效，不写 `EditorSettings`，下次启动仍默认只读。
- `set_host_tier` 不提升已有非默认会话；升级只作用于默认会话，降级会夹紧所有会话。
- 批准令牌 60 秒过期；过期后重试会作为工具失败回给模型，当前不自动续签。
- 批量批准、按工具类型记忆、审批历史列表属于 G73/G75，不在 G72。
