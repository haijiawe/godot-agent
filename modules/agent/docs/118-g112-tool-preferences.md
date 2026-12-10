# G112：按工具审批偏好

## 目标

G72 的批准是一次性的：同一个工具每次写都要重新点。G112 增加**按会话、按工具**的 `allow` / `deny` 偏好：

- `allow`：该会话后续调用此工具不再人工点批准，但仍走宿主 `request_confirmation()`，不是绕过确认门；
- `deny`：后续调用直接合成 `rejected_by_preference` 工具结果，模型可以继续下一步；
- 偏好随会话持久化，切换/重启仍在；清空会话同时清空偏好。

偏好粒度是“工具名”，不是“工具 + 参数”；这是产品取舍，避免把参数指纹也做成一套策略系统。

## 契约

### ChatStore

每个 Chat 新增：

```json
{
  "tool_preferences": {
    "workspace.apply_patch": "allow",
    "scene.mutate": "deny"
  }
}
```

写入前清洗：

- 最多 64 个键；
- 键必须是非空字符串、长度 ≤120；
- 值只接受 `allow` / `deny`，大小写归一为小写；
- 其他键值直接丢弃。

对外读取：

- `ChatStore::active_tool_preferences()` / `tool_preferences_of(id)`；
- `AgentHost::chat_tool_preferences(id="")` 空 id 取 active；
- `LlmAgent::state().tool_preferences`；
- `agent/stats.llm.tool_preferences` 白名单带出。

### 审批 API

`llm_approve` 从 2 参数扩为 4 参数：

```text
llm_approve(approve, reason="", remember=false, preference="")
```

- `remember=true` 时把 `preference`（必须是 `allow`/`deny`）写入当前 chat；不传则按 `approve` 推导；
- 审批记录新增 `preference` 字段，重载后保留；
- `ui_command` 的 `approve`/`reject` 同步接受 `remember`、`preference`；
- Workbench 的“总是允许”“总是拒绝”分别调用 `llm_approve(true, "", true, "allow")` 与 `llm_approve(false, ..., true, "deny")`。

### 工具循环门控

`_run_pending_tool_calls()` 对每个待执行调用：

1. 解析 canonical 工具名；
2. 读当前 chat 的偏好；
3. `deny`：不调用宿主，直接写入：

   ```json
   {"ok": false, "code": "rejected_by_preference",
    "message": "tool rejected by the saved per-chat preference"}
   ```

   然后继续下一个调用；
4. `allow`：先 `request_confirmation()` 取一次性 token，再以该 token 执行；
5. 无偏好：按 G72 的确认门等待人工批准。

批准后的重试复用 `pending_confirm_token`，不会因为“已经批准过”而丢掉 token；如果 `allow` 取 token 失败，则退回人工等待，而不是静默失败。

## 实现

- `engine/modules/agent/llm/chat_store.h/.cpp`：`tool_preferences` 字段、清洗、加载/保存、按 id setter；
- `engine/modules/agent/llm/llm_agent.h/.cpp`
  - `_tool_preference()`、`_auto_approve()`；
  - `_run_pending_tool_calls()` 的 deny/allow 分支；
  - `approve()` 4 参数与 `remembered` 返回；
  - `_append_message()` / `_append_tool_result()` 按 `chat_id` 写回。
- `engine/modules/agent/agent_host.h/.cpp`：`llm_approve` 绑定 4 参数，`ui_command` 校验 `remember`/`preference`。
- `engine/modules/agent/ui/agent_dock.h/.cpp`：`ApprovalAllowAlways`、`ApprovalRejectAlways`、`ApprovalPreferences`；审批区显示“工具偏好：无”或 `tool=允许/拒绝` 列表。
- `tests/fixtures/g73-project/addons/g73_probe/plugin.gd` + `tests/g73_chat.py`：批准时记住 allow、审批记录 `preference`、再次调用不再等待；拒绝时记住 deny、再次调用出现 `rejected_by_preference`；跨进程恢复偏好。
- `tests/fixtures/g6-project/addons/g6_probe/plugin.gd` + `tests/g6_workbench.py`：`approval_preference_controls` 断言三个控件存在，且两个按钮进入键盘焦点列表。

## 验证

构建日志 `docs/evidence/g111/build.log`（同一次最终构建）。

G73 phase one（真编辑器 + mock SSE + 真工具调用）：

```text
G73_RESULT=PASS
57 PASS / 0 FAIL
```

与 G112 直接相关的：

```text
G73_PASS=approval_tier
G73_PASS=approval_ask
G73_PASS=approval_waiting
G73_PASS=approval_approve
G73_PASS=approval_remember_allow
G73_PASS=approval_record_preference
G73_PASS=approval_again_ask
G73_PASS=approval_again_done
```

拒绝路径：

```text
G73_PASS=deny_remember
G73_PASS=deny_again_rejected
```

跨进程恢复：

```text
G73_PASS=restored_persist_preferences
```

G72 回归 30/0，证明原有一次批准/拒绝/取消没有被打断；G6 57/0，`approval_preference_controls` 通过。日志：`docs/evidence/g112/g73-phase-one.log`、`docs/evidence/g112/g72-approval.log`。

## 边界

- 偏好是**会话级**，不是工程级、也不是全局；换会话不会继承。
- 偏好键是 canonical 工具名。模型返回的 `function.name` 先经 `_resolve_tool_name()` 还原；还原失败时不会命中偏好，仍走正常确认/错误路径。
- `allow` 不是跳过宿主确认门：仍调用 `request_confirmation()`，仍受只读档、危险档、`dry_run` 和参数校验约束；只是把“人工点击”替换为“会话内预授权”。
- 偏好不按参数区分：一旦允许 `scene.mutate`，该会话所有 `scene.mutate` 都不再弹批准。需要更细粒度时应先清空会话或改回逐次批准。
- 没有“偏好管理”独立面板；当前只能通过“总是允许/总是拒绝”写入，`clear_messages()` 清空。删除单个偏好的 UI 尚未提供。
- 偏好不会改变审批历史；`approvals` 仍逐次记录，最多 50 条。
