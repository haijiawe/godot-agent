# G136：工具能力降级（tools=false 不发工具）

## 问题

G109 的 `capabilities.tools` 只是描述：`llm/describe` 和 `ui_state` 会显示模型是否支持工具调用，但 `LlmAgent::_build_tools()` 无条件把当前会话可见的全部工具（117 个）塞进请求。对不支持 function calling 的网关，请求会直接 400；对只支持文本的模型，这是一次无意义的上下文膨胀。

## 改动

`LlmAgent::_build_tools()` 开头增加能力门：

```cpp
if (!bool(capabilities().get("tools", true))) {
    return Array();
}
```

`build_chat_request()` 已有的行为是：`tools` 为空时不写 `tools` 和 `tool_choice`。因此 `capabilities.tools=false` 时请求退化为纯文本 chat，模型正常回文本，`phase=done`；不会出现空工具列表或 `tool_choice` 悬空。

判定顺序：先看能力门，再看 `host/session_id`。这样即使外部会话尚未绑定，能力位也能决定请求形状。

## 验证

扩展 `tests/g7_external.py` 的 mock LLM：记录每个 `/v1/chat/completions` 请求体。

1. 默认 g7-mock（assumed，tools=true）：首次 `ask` 后，请求体带非空 `tools`。
2. 配置 `capabilities={"tools": false}`：`ask "G7 no tools"` 后 `phase=done`，最后一条请求体没有 `tools`，也没有 `tool_choice`。
3. 清空 override（gpt-4o，tools=true）：再 `ask`，请求体重新带 `tools`。

结果：

```text
G136_TOOL_GATE=PASS
G7_EXTERNAL=PASS
G7_RESULT=PASS
G5_RESULT=PASS（4.68s，默认工具路径未回退）
```

`tools/check.py`：117 tools / 12 capabilities / 142 Python files，OK。

构建：`EXIT=0`，115.33s（`g136-build-1.log`，`INFO: Time elapsed: 00:01:09.37`）。

## 边界

- 只做工具能力降级，不做“模型故障切换/多端点轮询”。`tools=false` 是配置事实，不探测真实网关能力。
- 未知模型仍按 assumed（tools=true）处理，避免自定义网关静默失去工具。
- 不改变视觉门：`vision=false` 仍只影响截图是否随请求发送，不影响工具。
- 不改变工具可见性/审批/配额：`tools.list` 与外部桥的 `tools/list` 仍按会话授权返回；这里只决定 LLM 请求体是否携带工具 schema。
