# G142 失败工具调用编辑参数后重试

> 状态：**完成（本机真机验收）**。G132 只能按原参数重跑失败调用；参数写错时用户只能重新向模型提问。G142 在工具详情里加 JSON 参数编辑器，并让 `ui_command retry` 接受 `args`，重试前同时改写聊天历史里的 assistant `tool_calls` 与实际执行参数。

## 1. 问题

真实失败里有一类不是“环境暂时没准备好”，而是模型把参数写错了：

- 路径写成 `res://shot.png`，实际文件叫 `res://shots/shot.png`；
- 节点路径多了/少了一层；
- 工具需要 `include_defaults`、`coordinate_space` 之类的开关，模型漏了。

G132 的同参数重试对这类错误只会再失败一次。参数必须由人改，而且改完要和历史一致，否则模型下一轮看到的是旧参数，会继续按旧参数推理。

## 2. 后端

### 2.1 `LlmAgent::retry_tool`

签名改为：

```cpp
Dictionary retry_tool(const String &p_call_id,
        const Dictionary &p_args = Dictionary(),
        bool p_override_args = false);
```

- `p_override_args=false`：沿用 assistant 消息里保存的 `function.arguments`，与 G132 完全一致。
- `p_override_args=true`：使用 `p_args`，并把同一条 assistant `tool_calls` 里的 `function.arguments` 替换为它的紧凑 JSON。显式 `{}` 是合法值，表示清空原参数。
- 重试前仍只接受 `ok=false` 且不是 `rejected_by_user` / `cancelled` 的调用；旧 `tool` 结果被删除，工具名和 `call_id` 不变。
- 返回值新增 `args_edited`，UI 和外部调用都能区分“原参数重试”和“编辑后重试”。

### 2.2 Host 与外部命令

- `AgentHost::llm_retry_tool(call_id, args = {}, override_args = false)`
- `AgentHost::llm_retry_tool_chat(chat_id, call_id, args = {}, override_args = false)`
- `agent/ui_command { action: "retry", call_id, args }`：只要请求里出现 `args` 键，就按编辑参数处理；没有 `args` 键则沿用原参数。`args` 必须是 JSON 对象，否则 `-32602 invalid args`。

“出现键”而不是“字典非空”是必要的：否则无法用 `{}` 清空参数，也会把“没传 args”误判成“清空参数”。

## 3. Workbench

- 失败工具卡的详情窗口新增 `CardRetryEdit`（“编辑参数并重试”），只在 `kind=tool`、`retryable=true` 且 `call_id` 非空时显示。
- 点击后打开 `ToolRetryDialog`：
  - `ToolRetryArgs`：预填当前卡片 `args` 的格式化 JSON；
  - `ToolRetryStatus`：显示解析/重试错误；
  - `ToolRetrySubmit`：校验 JSON 对象后调用 `llm_retry_tool(call_id, args, true)`。
- JSON 解析失败或不是对象时只更新状态文字，不发起重试，对话框保持打开。
- 成功后才关闭对话框，并在聊天状态栏提示“已用编辑后的参数重新执行失败的工具”。
- 详情窗口和编辑窗口都是 `AcceptDialog`，而 AcceptDialog 子窗口互斥；打开编辑器前先 `card_dialog->hide()`，否则引擎拒绝第二个 exclusive child。

## 4. 验收

`tests/g132_tool_retry.py` 在原 G132 流程上增加两段：

1. **原生编辑器**：mock 先读 `res://g132-edit-missing.txt` 失败；探针打开 `CardDetails*`，点 `CardRetryEdit`，断言 `ToolRetryArgs` 预填旧路径；先提交 `{` 断言状态含 `JSON` 且工具计数不变；再提交 `{"path":"res://main.gd"}`，等待完成后断言：
   - `G132_PASS=edit_retry_done`、`edit_tool_count`、`edit_retry_text`；
   - `edit_card_ok`、`edit_card_args_updated`（卡片参数已变为 `res://main.gd`）；
   - `edit_history_args`（assistant `tool_calls` 的 arguments 已改写）；
   - `edit_single_result`（旧 tool 结果被替换，没有重复）。
2. **外部命令**：mock 先读 `res://g132-edit-ui-missing.txt` 失败；探针调用 `ui_command` 带 `args={"path":"res://project.godot"}`，断言 `args_edited=true`、工具计数 2、回答 `G132_EDIT_UI_OK`、卡片参数已更新。

结果：

```text
G132_PASS=edit_asked ... G132_PASS=edit_ui_card_args
G132_FAILURES=0
G132_RESULT=PASS
```

回归：G6 Workbench `G6_RESULT=PASS`，G5 LLM 循环 `G5_RESULT=PASS`；`tools/check.py` 为 117 tools / 12 capabilities / 143 Python files。

日志：`docs/evidence/g142/`。

## 5. 边界

- 只对已失败的单个工具调用开放；成功调用、用户拒绝、取消、等待确认仍不显示编辑入口。
- 编辑的是工具参数，不是工具名或 `call_id`；换工具仍需重新向模型提问。
- 只校验“JSON 对象”，不按工具 schema 预检；字段类型/枚举/必填仍由工具自己的参数校验返回错误。
- 写工具重跑仍走确认门和按工具偏好，不会因为编辑过参数而跳过批准。
- 不提供表单化的逐字段编辑器；复杂嵌套参数仍要手写 JSON。
- 一次只处理一个 `call_id`，没有批量编辑/批量重试。
- 编辑后的 assistant 参数会进入当前会话历史（随 ChatStore 持久化）；编辑器本身不保存“草稿”，下次打开按当前卡片参数重新预填。
