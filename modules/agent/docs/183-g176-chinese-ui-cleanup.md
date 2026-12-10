# G176 Agent 前端中文显示清理

## 背景

用户要求先把 Agent 前端的用户可见中文清理干净，再继续后续开发。范围限定在展示层：不改工具协议、工具名、文件路径和内部英文错误契约。

## 上游翻译审计

- `editor/translations/editor/zh_Hans.po`：6570 条，真正缺失翻译 0 条。
- `editor/translations/editor/zh_Hant.po`：6251 条，缺失 0 条。
- `editor/translations/extractable/zh_Hans.po`：73 条，缺失 0 条。
- `editor/translations/properties/zh_Hans.po`：4416 条，缺失 0 条；同文条目主要是 `HDR / iOS / Android / Vulkan / GDExtension / Camera2D` 等专有名词与格式名。

结论：Godot 编辑器自带中文已完整，问题集中在项目自己的 Agent UI 把后端状态值和技术字段直接显示出来。

## 改动

文件：`engine/modules/agent/ui/agent_dock.cpp`

### 状态与卡片类型

- `_status_label()` 补齐 `planning / executing / verifying / repairing / streaming / retrying / rate_limited / starting / exited / stopped / pending / approved / rejected / expired / skipped / paused / blocked / info / unknown`。
- 新增 `_card_kind_label()`：`message / tool / approval / plan / error / note` 分别显示为消息、工具、审批、计划、错误、提示。
- 卡片详情、卡片右上角状态、任务顶部、任务状态行、步骤详情、团队列表、逐轮轨迹、运行时列表和最近轨迹全部走中文映射，不再直接显示 `streaming / executing / ok / info`。

### 用户可见文案

- `Agent 工作窗` → `智能体工作窗`；`Chat 页` → `对话页`。
- `token` → `词元`；`USD` → `美元`；`SSE` → `流式响应`；`rate_limited` → `限流状态`。
- `Anthropic Messages` → `Anthropic 消息协议`；`vision=false` → `视觉能力标记`；`tools=false` → `工具能力关闭时`。
- `HTTP %d` → `请求返回 %d`；`unified diff` 保留格式名，其余 `diff` 改为“差异”。
- `%d error / %d warning` → `%d 个错误 / %d 个警告`；`run / pid` → `运行 / 进程`；`tok / ms` → `词元 / 毫秒`。
- 三个英文兜底错误改为中文：`未知错误`、`工作模式切换失败`、`团队策略无效`。
- 聊天模型选择器的 `custom` 不再原样显示，改为“自定义接口”；内置提供商使用目录里的中文/品牌 label。

## 验收

- 构建：`BUILD_EXIT=0`（`platform=windows target=editor accesskit=no d3d12=no module_agenthost_enabled=no module_agent_enabled=yes -j6`）。
- `python tests/g166_workbench_layout.py --exe ...`：`G166_CHECKS=35`，通过。
- `python tests/g168_chat_context.py --exe ... --headful`：`G168_EXIT=0`、`G168_FAILURES=0`，22 项全通过；截图见 `docs/evidence/g176/workbench-team-context.png` 与 `workbench-team-context-float.png`。headless 模式下截图与浮动窗口检查因没有可用窗口/纹理失败，与文案改动无关。
- `python tests/g173_chat_model_picker.py --exe ...`：`G173_EXIT=0`、`G173_FAILURES=0`，39 项全通过。修复前夹具没有隔离 `APPDATA`，会读取用户真实 `EditorSettings` 里的 `auto/deepseek-v4.1-flash` 与 13 个模型，导致 `settings_default_model` 等断言失败；现在启动编辑器时把 `APPDATA`/`LOCALAPPDATA` 指到临时目录。验收前后用户真实 `editor_settings-4.5.tres` 的 SHA-256 与 mtime 均未变化。
- `python tests/g171_provider_settings.py --exe ...`：`G171_FAILURES=0`，87 项全通过。
- `python tools/check.py`：123 tools / 12 capabilities、Python 语法 OK。

## 已知边界

- `AgentHost` 和工具层返回的英文错误消息仍按内部契约保留；UI 只翻译展示层与兜底文案。
- `API / JSON / OpenAI / Anthropic / HTTP` 等标准技术缩写保留英文。
- `task.plan`、`agent.team` 等工具名保持英文，避免破坏调用协议。
