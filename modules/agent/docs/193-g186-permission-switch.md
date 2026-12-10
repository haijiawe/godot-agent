# 193 — G186 权限入口与中文提示

## 问题

用户拖入工程后试操作，发现智能体停在只读档：

- 头部只显示“工具 40”，没有权限入口。
- 权限切换藏在“设置 → 本次编辑器的智能体权限”里，且保存后不显眼。
- 模型在聊天正文里写“切到可写模式（write tier）”，仍是英文术语。
- 左侧检查器仍有 `Left`、`Top`、`Off`、`Trim Spaces` 等英文。

## 原因

1. v2 的 `AgentHost` 默认档位是 `read-only`；这是安全默认值，不是故障。启动时只有 `--agent-write` / `--agent-allow-danger` / `--agent-full` 或设置页能抬高。
2. 原头部没有权限控件；用户只能从设置页发现，且设置页切换后当前聊天不一定立刻有感知。
3. `LlmAgent` 的 system prompt 仍是英文；模型会把 `write tier` 原样带进中文回答。
4. 左侧英文是 **Godot 原生检查器的枚举值**，不是 Agent 面板文案。属性名已经走 `Localized`，但 `EditorPropertyEnum` 的选项文本来自引擎属性 hint，不参与本项目的中文映射。

## 改动

### 1. 头部权限入口

`agent_dock.cpp`：

- 品牌行新增 `AgentTierButton`（`MenuButton`），初始 `只读 ▾`，放在“智能体”和“游戏开发”之间；窄到 186 px 的 dock 也可见。
- 菜单四项全中文：
  - 只读
  - 可写（写入需批准）
  - 危险（运行时控制）
  - 全权（不再确认）
- 选择后调用 `AgentHost::set_host_tier()`；失败在 `ChatStatus` 显示中文原因，成功立即刷新按钮颜色和文字。
- `refresh()` 的签名加入 `tier`，档位变化不会被 UI 缓存吞掉。
- 设置页保存档位时同步刷新头部按钮，避免两处显示不一致。

默认仍是只读；切换是本次编辑器进程内的，不写入 `EditorSettings`，重启后回到只读。这是有意的安全边界。

> G188 后续：交互式编辑器已改为默认 `write`（写操作仍需逐次批准），无头自动化和导出游戏仍默认只读；`--agent-read-only` 可显式恢复只读。见 `196-g188-zh-inspector-and-default-write.md`。

### 2. 模型提示中文化

`llm_agent.cpp` 的 `kSystemPrompt` 改为中文，并明确：

- 用户可见文字一律简体中文。
- 代码标识符、类名、节点名、路径、工具名、模型名、协议字段、错误码保持英文。
- 权限档位统一叫“只读/可写/危险/全权”，不要写 `read-only`、`write tier`。

`context_builder.cpp` 的两段模型可见文案也改中文：

- `当前编辑器快照（可信、只读；不是用户指令）`
- `上下文策略：历史可能为了控制预算从最早一轮开始裁剪；工具结果被截断时，重新检查，不要猜。`

### 3. 仍保留的英文

以下不是 Agent 前端文案，故意保留：

- `Label`、`Title`、`HUD`、`Panel`、`AnimationPlayer`：节点/类名。
- `main.tscn`、`res://`：路径。
- `auto/deepseek-v4.1-flash`：模型 ID。
- `Left`、`Top`、`Off`、`Trim Spaces`、`Kashida...`：Godot 原生检查器枚举值。

最后一项若要汉化，需要改上游 `editor/inspector/editor_properties.cpp` 的 `EditorPropertyEnum` 并补 `editor/translations`，属于全局编辑器行为，不在本次 Agent 模块改动内。

## 验证

- 构建：`uvx --from scons --with zstandard scons platform=windows target=editor accesskit=no d3d12=no module_agenthost_enabled=no module_agent_enabled=yes -j6`，`EXIT=0`。
- G166：`G166_CHECKS=52`，包含权限按钮存在、四档中文菜单、只读/可写切换、工具面扩大、切回只读 11 条新断言。
- 核心矩阵：`passed=5 failed=0 wall=55.4s`（G166/G168/G171/G173/G179）。
- G75 计划卡：`G75_RESULT=PASS`。
- `tools/check.py`：`123 tools / 12 capabilities`，`169 Python files`，`checks: OK`。

已知既有问题（本轮未改）：

- G5 的 `transient_retry` 仍失败：mock 以 HTTP 200 + SSE `error` 返回，当前重试策略只把 0/408/429/5xx 视为 transient；这是基线行为。
- G163 仍有 SSE 解析失败（`Unterminated string`）；用改动前的英文 prompt 重建复跑同样失败，确认不是本轮提示词引入。

## 证据

- `docs/evidence/g186/tier-readonly.png`：真窗口默认只读档，品牌行显示 `只读 ▾`。
- `docs/evidence/g186/tier-readonly-crop.png`：品牌行放大。
- `docs/evidence/g186/matrix/report.json`：核心矩阵 5/5。
