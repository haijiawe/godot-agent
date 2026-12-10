# G177 Agent 运行时提示与错误中文化

## 背景

G176 已经清理状态值、卡片类型和主要展示文案，但 Workbench 仍会把 `AgentHost` / `LlmAgent` 返回的英文错误消息、上下文裁剪原因、Problems 严重级别和文件动作直接拼到界面上。用户要求继续按“该中文的中文、英文的英文”收尾。

本轮只改 UI 展示层，不改 `AgentHost`、`LlmAgent` 和工具层的错误消息契约，也不改错误码、工具名、模型 ID、路径和协议字段。

## 改动

文件：`engine/modules/agent/ui/agent_dock.cpp`

### 宿主与模型错误

新增 `_error_message_label()`，集中映射用户能在界面上碰到的宿主/模型错误：

- 会话：`chat id was not found`、`unknown chat`、`no active chat`、`session does not exist`、`parent chat was not found`、`team chat was not found`。
- 模型切换：`model id cannot be empty`、`chat is busy; cancel or wait before switching models`、`an LLM request is already running or waiting for approval`。
- 工作模式与权限：`unknown work mode`、`work modes are editor-only`、`unknown session tier`、`runtime tier changes are editor-only`、`cancel the current LLM run before changing ...`。
- 团队与子代理：`no team policy is configured for this project`、`team policy is invalid`、`unknown team role`、`at most 4 subagents may run for one parent chat`、`the host subagent limit is 32 ...`、`write_paths cannot contain '..'` 等。
- 审批与重试：`confirmation token is unknown, expired or already used`、`no tool call is waiting for approval`、`only failed tool calls can be retried`、`tool result is not a JSON object`。
- 兜底：空消息、`unknown`、`error` 显示“未知错误”；`LLM budget exhausted...` 显示“模型预算已用尽；请提高预算或新建会话”。

所有 `chat_status`、审批条、重试对话框、团队页、角色页、上下文条和聊天错误行都改为走该映射。`state.last_error`、子代理 `error`、Activity 工具调用 `message` 也统一处理。

### 上下文裁剪

新增 `_context_reason_label()` 与 `_context_reason_detail()`：

- `system_truncated` → 系统提示截断
- `newest_turn_truncated` → 最新回合截断
- `context_budget` → 上下文预算
- `truncated_turn` → 回合截断
- 对应 detail 分别显示“编辑器快照为适配上下文预算已缩短”“最新回合本身超出预算，已被缩短”“已省略最早的对话”“工具输出或助手文本已缩短”。

### 其他展示值

- Problems 的 `severity`：`error / warning / info` → 错误 / 警告 / 提示。
- 资源列表的 `kind`：`scene / script / image / resource / file` → 场景 / 脚本 / 图片 / 资源 / 文件。
- 资源动作：`open / read / write / use` → 打开 / 读取 / 写入 / 使用。
- 逐轮轨迹成本单位由 `$%.6f` 改为 `%.6f 美元`。
- 模型保存成功提示中的提供商 id 走 `_provider_display_label()`，`custom` 不再显示为英文。
- 团队策略重载成功提示的默认角色走 `_role_label()`；最近任务和排队任务缺少 `role_label` 时也回退到中文角色名。

## 保留英文的边界

- 工具名：`task.plan`、`agent.team`、`workspace.*`、`engine.*` 等保持英文。
- 协议与格式：`API / JSON / HTTP / OpenAI / Anthropic / SSE`、`res://`、`user://`、`write_tools`、`write_paths`、`timeout_ms` 保持英文。
- 标识符：模型 ID、提供商 id、调用 ID、会话 ID、文件路径、扩展名、错误码保持英文。
- Godot 引擎自身的诊断消息（脚本解析错误、资源导入错误等）可能仍是英文，本轮不翻译引擎诊断正文。

## 验收

- 构建：`BUILD_EXIT=0`（`platform=windows target=editor accesskit=no d3d12=no module_agenthost_enabled=no module_agent_enabled=yes -j6`）。
- `python tests/g166_workbench_layout.py --exe ...`：`G166_CHECKS=35`，通过。
- `python tests/g168_chat_context.py --exe ... --headful`：`G168_EXIT=0`、`G168_FAILURES=0`，22 项通过。
- `python tests/g171_provider_settings.py --exe ...`：`G171_FAILURES=0`，87 项通过。
- `python tests/g173_chat_model_picker.py --exe ...`：`G173_FAILURES=0`，39 项通过。
- `python tools/check.py`：123 tools / 12 capabilities、Python 语法 166 文件 OK。
