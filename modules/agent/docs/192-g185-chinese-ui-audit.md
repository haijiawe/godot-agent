# G185 Agent 前端中英文边界审计

## 目标

用户确认的原则是：**前端用户可见文案中文，代码和需要保持可读性的技术标识英文**。

G185 按这条界线重新扫了一遍 Agent 前端，修掉残留的 Latin-1 乱码风险，同时把计划卡里直接透出的英文任务状态改成中文。工具名、属性名、资源路径、模型 ID、错误码和协议字段不动。

## 修复

### 1. 原生 UTF-8 字面量

Godot 4.8 的 `String(const char *)` 按 Latin-1 解释，只有 `String::utf8(...)` 才按 UTF-8 解析。以下位置直接赋了中文字面量，现全部显式 `String::utf8(...)`：

| 位置 | 原文 | 修复 |
|---|---|---|
| `AgentDock::_render_agents_roster()` | `String("成员")` | `String::utf8("成员")` |
| `AgentDock` 工具数占位 | `set_text("—")` | `set_text(String::utf8("—"))` |
| Problems / Diff 状态占位 | `set_text("—")` | `set_text(String::utf8("—"))` |
| 场景上下文脚本占位 | `String script_label = "—"` | `String::utf8("—")` |
| 场景上下文选中占位 | `selection_short = "—"` | `String::utf8("—")` |
| 工作模式 / 团队策略错误兜底 | `"工作模式切换失败"`、`"团队策略无效"` | `String::utf8(...)` |
| 聊天原文工具箭头 | `vformat("  → ...")` | `vformat(String::utf8("  → ..."))` |
| 子代理团队预演提示 | `preview["approval"] = "负责人…"` | `String::utf8(...)` |

### 2. 提供商名称

`Kimi（Moonshot）`、`Ollama（本机）`、`LM Studio（本机）` 原来作为裸 `const char *` 传给 `_add_provider(const String &p_label, ...)`，中文括号会按 Latin-1 解码。已改为 `String::utf8(...)`。

品牌名本身保持原文：`OpenAI`、`Anthropic`、`Google Gemini`、`DeepSeek`、`OpenRouter`、`SiliconFlow`、`Groq`、`Mistral`、`xAI` 不改。

### 3. 计划卡状态

`ChatPresentation` 新增 `_task_state_label()`：

| 协议值 | 显示 |
|---|---|
| `planning` | 规划中 |
| `queued` | 排队中 |
| `executing` / `running` | 执行中 |
| `verifying` | 验收中 |
| `repairing` | 修复中 |
| `done` | 完成 |
| `failed` / `error` | 失败 |
| `skipped` | 已跳过 |
| `pending` | 待执行 |
| `paused` | 已暂停 |
| `stopped` | 已停止 |

计划卡正文的“状态 …”、步骤行的 `[状态]`、验收进度都用中文；卡片内部的 `status` / `plan_state` 仍保留英文协议值，供 UI 做状态色和定位。

步骤行的 `·` 分隔符也改用 `String::utf8(" · ")`，避免中文步骤后面出现 `Â·`。

### 4. 助手卡标题

助手消息卡标题从 `Agent` 改成 `智能体`，和上下文栏、团队页、审批页的叫法一致。

## 保持英文的部分

以下内容有意不改：

- C++ / GDScript 类名、函数名、变量名、属性键。
- 工具名：`scene.node.get`、`agent.team`、`llm_ask` 等。
- 模型 ID：`claude-sonnet-4-5`、`gpt-4o-mini`、`deepseek-chat` 等。
- 资源路径、节点路径、`res://` / `user://`。
- 协议字段、错误码、`HTTP` / `SSE` / `JSON` / `token` 等技术缩写。
- 品牌名和接口名。

## 验证

### 构建

```powershell
cd D:\godot-master\godot-master
uvx --from scons --with zstandard scons platform=windows target=editor `
  accesskit=no d3d12=no module_agenthost_enabled=no module_agent_enabled=yes -j6
```

结果：`EXIT=0`，`18.30s`，链接成功。

### G179 真窗口

```powershell
D:\Dev\Python315\python.exe tests\g179_artifact_drop.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe `
  --timeout 240 --evidence-dir docs\evidence\g185\final `
  --shot-drop docs\evidence\g185\final\artifact-drop-overlay.png `
  --shot-filled docs\evidence\g185\final\artifact-drop-filled.png `
  --shot-os docs\evidence\g185\final\os-file-drop.png
```

结果：`G179_CHECKS=87`，`EXIT=0`。截图里“选中 — · 脚本 —”、附件卡标题/路径、空态动作卡均为正常中文，无 `æ` / `Â` 乱码。

### 核心矩阵

```powershell
D:\Dev\Python315\python.exe tools\test_matrix.py --jobs 1 `
  --evidence-root docs\evidence\g185\matrix2 `
  --report docs\evidence\g185\matrix2\report.json
```

结果：`passed=5 failed=0 wall=39.7s`（G166 / G168 / G171 / G173 / G179）。

说明：第一次矩阵运行时 G179 的内部拖拽出现一次焦点竞态（4/5），同一二进制单独跑 G179 为 `87/0`，第二次矩阵为 `5/5`。该现象是测试窗口抢焦点的偶发问题，不是本次文案修改引入；后续若再遇到，先单独重跑 G179 再判断。

### 计划卡回归

```powershell
D:\Dev\Python315\python.exe tests\g75_cards.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe --timeout 240
```

结果：`G75_RESULT=PASS`，`EXIT=0`。

### 仓库检查

```powershell
D:\Dev\Python315\python.exe tools\check.py
```

结果：`123 tools / 12 capabilities`，`169 Python files`，`checks: OK`。

## 证据

- `docs/evidence/g185/final/artifact-drop-filled.png`：拖入 `project.godot` 后的附件卡片。
- `docs/evidence/g185/final/artifact-drop-overlay.png`：拖拽投放层。
- `docs/evidence/g185/final/os-file-drop.png`：本机 `.txt` 附件卡片，上下文栏显示正常中文破折号。
- `docs/evidence/g185/matrix2/report.json`：核心矩阵 5/5、39.7s。
- `docs/evidence/g185/matrix2/g171/g171-provider-regression.png`：提供商设置页。

## 边界

- 这是本机 `zh_Hans` 编辑器语言下的文案审计；Godot 语言包本身负责菜单/按钮/对话框，Inspector 属性名仍由 `interface/inspector/default_property_name_style` 独立控制。
- 插件自定义属性、脚本导出变量、Shader uniform 不在 Godot 属性翻译表内，仍可能回退英文；这属于上游翻译覆盖范围，不是 Agent 前端的漏翻。
- 本机编辑器设置已切到 `Localized`，但仓库产品默认值仍是 Godot 的 `Capitalized`；发布版是否改默认值不在本次改动内。
