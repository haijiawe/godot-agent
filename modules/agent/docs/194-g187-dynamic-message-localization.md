# 194 G187 动态消息中文化（只恢复汉化，不动默认权限）

## 背景

G186 已提交静态界面、系统提示和大部分运行时提示的中文。G187 曾在工作树里追加一轮“动态内容中文化”，同时夹带了“交互式编辑器默认改可写”和新的默认权限测试夹具；因为用户要求先撤回，这些未提交改动被整包回滚。

回滚后确认“附加组件页崩了”的真实原因是临时工程里遗留的 `@tool` 探针自动打开项目设置并 `quit(0)`，与汉化无关。因此本轮只恢复 G187 的汉化部分，**不恢复默认权限改动，不新增测试夹具**。

## 改动

- `engine/modules/agent/llm/chat_presentation.cpp`
  - 新增 `_has_cjk()`：只有原文已含中文时才原样透传；纯英文工具消息不再直接显示。
  - 新增 `_error_code_label()`：把 `invalid_params`、`not_found`、`permission_denied` 等协议错误码映射为中文。
  - 新增 `_error_card_text()`：模型未配置、预算用尽、限流、HTTP/连接/流式失败等 `last_error` 转中文；未知错误落到“请求失败，请查看运行日志后重试。”
  - `_result_summary()` 不再把整段英文 JSON 塞进工具卡：成功显示“已完成”，用户拒绝/批准过期/取消显示对应中文，其余按错误码映射。
  - `_task_state_label()` 未知状态不再回显英文枚举。
- `engine/modules/agent/ui/agent_dock.cpp`
  - `_error_message_label()` 对未命中的纯英文消息给中文兜底；已含中文的消息原样保留。
  - 状态、卡片类型、上下文原因、资源类型/动作、严重级别的 fallback 从英文枚举改为中文。
- `tests/fixtures/g75-project/addons/g75_probe/plugin.gd`、`tests/g75_cards.py`
  - 增加两条断言：被拒绝的工具卡显示“已拒绝”，普通工具卡显示中文摘要且不再包含整段 JSON。

保留英文的边界不变：工具名、路径、模型 ID、协议字段、错误码仍按原样显示；工具卡详情仍可展开原始 JSON。

## 验证

- 构建：`scons platform=windows target=editor accesskit=no d3d12=no module_agenthost_enabled=no module_agent_enabled=yes -j6` 通过。
- `python tools/check.py`：`123 tools / 12 capabilities / 169 Python files` 通过。
- `tests/g166_workbench_layout.py`：无头 52 项、真窗口 54 项通过。
- `tests/g75_cards.py`：PASS，含新增中文摘要断言。
- `tools/test_matrix.py`：5/5 通过，31.5s（g166 / g168 / g171 / g173 / g179）。
- 真窗口截图：`docs/evidence/g187/chat.png`、`docs/evidence/g187/team.png`。

## 明确未做

- 不修改 `AgentHost::_read_cmdline()` 的默认权限；交互式编辑器仍按 G186 的默认只读启动。
- 不新增 `tests/g187_default_tier.py` 或 `tests/fixtures/g187-default-tier/`。
- 不修改 Godot 原生检查器枚举值（`Left/Top/Off/Trim Spaces` 等）；它们来自属性 hint，不属于 Agent 文案层。
