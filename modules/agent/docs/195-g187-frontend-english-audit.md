# 195 G187 前端英文残留审计（Agent 八页 + 设置三页）

## 背景

用户要求“直接去看看哪些可以汉化，前端的各种英文”。本轮用真编辑器（4.8.beta）逐页打开右栏八页、设置三页和模型管理对话框，截图核对，不用源码猜测。

结论先说：**Agent 自己的界面已经没有用户可读的英文文案**。剩下的英文分三类：技术标识（工具名、模型 ID、路径、URL、协议字段、错误码）、品牌名（OpenAI / Anthropic / DeepSeek）、Godot 原生检查器（属性枚举值和少量未翻译属性名）。前两类按约定保留，第三类不属于 Agent 文案层。

## 改动

- `engine/modules/agent/ui/agent_dock.cpp`
  - 新增 `_session_display_label()`：活动页的 `会话 s1` 改为 `会话 1`；仍保留内部 `s1` 作为数据，不写入界面。
  - 活动页调用记录的 `code` 为 `ok` 时显示 `-`，不再在“成功”旁边多显示一个英文 `ok`；失败错误码仍原样显示。
  - 能力摘要里的内置来源 `deepseek` 走 `_provider_display_label()`，显示为 `DeepSeek`。

## 逐页审计结果

| 页面 | 结果 | 仍显示的英文 |
|---|---|---|
| 对话 | 中文 | 模型 ID（`auto/deepseek-v4.1-flash`）、代码片段、工具名 |
| 团队 | 中文 | 角色 ID 仅自定义策略出现；内置角色全中文 |
| 审批 | 中文 | 工具名、参数 JSON 键名 |
| 资源 | 中文 | 文件路径、节点路径、资源类名 |
| 任务 | 中文 | 工具名 `task.plan`、步骤里的路径 |
| 活动 | 中文 | 工具名、调用 ID、失败错误码 |
| 问题 | 中文 | 脚本路径、GDScript 原始报错 |
| 差异 | 中文 | diff 原文、文件路径 |
| 设置·模型 | 中文 | `OpenAI 兼容` / `Anthropic 兼容`、接口 URL、模型 ID |
| 设置·对话 | 中文 | 无 |
| 设置·模式与缓存 | 中文 | `DeepSeek` 品牌名、`131k` 单位 |
| 模型管理 | 中文 | 模型 ID 列表 |

## Godot 原生检查器

左侧检查器里 `Left / Top / Off / Trim Spaces` 是 `EditorPropertyEnum` 的**枚举值显示文本**，来自属性 hint；`Kashida Justification / Word Justification / Skip Last Line` 是 `zh_Hans.po` 里没有条目的原生属性名。它们不属于 Agent 模块，改它要动上游 `editor/inspector/editor_properties.cpp` 和编辑器翻译表，会影响所有项目。本轮**没有**改上游。

## 验证

- 构建：`scons platform=windows target=editor accesskit=no d3d12=no module_agenthost_enabled=no module_agent_enabled=yes -j6` 通过（32.9s）。
- `python tools/check.py`：`123 tools / 12 capabilities / 169 Python files` 通过。
- `tests/g166_workbench_layout.py`：无头 52 项通过；`tests/g75_cards.py`：PASS。
- 真窗口截图：`docs/evidence/g187/activity-cn.png`（活动页“会话 1”）、`docs/evidence/g187/settings-advanced-cn.png`（“来源：内置（DeepSeek）”）。

## 明确未做

- 不修改交互式编辑器默认权限；仍是 G186 的 `read-only` 起步，顶部 `只读 ▾` 可切到可写/危险/全权。
- 不修改 Godot 原生检查器枚举和属性翻译；需要单独的上游补丁与全项目回归。
