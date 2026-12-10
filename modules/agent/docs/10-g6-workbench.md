# G6：原生 Workbench

目标：把 G5 的 LLM 循环变成编辑器里能用的工作台，而不是只有 API。仍然不写 GDScript 热路径，不引入 WebView，不在 Dock 里复制工具逻辑。

## 1. 结构

`AgentDock` 是 `EditorDock`，只有视图与少量动作：发聊天、扫诊断、预览/接受/拒绝 Diff、设置模型、定位资源。所有执行都回到 `AgentHost`：

| Tab | 数据源 | 动作 |
|---|---|---|
| Chat | `llm_state()` / `llm_history()`，每 30 帧按 revision 刷新 | `llm_ask` / `llm_retry` / `llm_cancel` / `llm_reset` |
| Approvals | 所有会话的待批准工具（G120） | 允许/拒绝/打开会话 |
| Resources | `llm_resources()`：当前会话触碰过的文件（G133） | 双击 `FileSystemDock::navigate_to_path()` |
| Tasks | `get_snapshot()` 的 `task`（G9 新增） | 只读 |
| Activity | `get_snapshot()` 的 `last_call` 与 `runtime.runs` | 只读 |
| Problems | `workspace.diagnostics`，扫描工程内最多 128 个 `.gd` | `edit_script(path, line)` 跳转 |
| Diff | `workspace.apply_patch` 的 `preview/files` | 先 `dry_run`，再确认写盘 |

## 2. Chat

- 输入框回车或“发送”只调用 `llm_ask`，不等待；流式正文由每帧 `poll()` 推进。
- Dock 每 30 帧检查 `LlmAgent::get_revision()`，只在 revision 或 `call_count` 变化时重建视图，空闲时不产生 UI 工作。
- 聊天记录跳过 system，显示 user / assistant / tool；assistant 的 `tool_calls` 以 `→ tool_name args` 展示；当前流式正文以 `[assistant · streaming]` 追加。
- “取消”只取消当前流；“新会话”清空消息与计数。
- “上下文”按钮打开 `ContextPanel`，显示 token 预算、裁剪理由、工程快照与编辑器上下文（选中节点、当前脚本、最近场景）；打开时立即 `_render_context()`，不依赖 revision 刷新。
- 工具结果带可读图片路径时，工具卡渲染 `CardImage*` 缩略图（240×135），点击复用卡片详情；详情里图片最大 480 宽，路径只在 UI 使用，不进入模型上下文。
- 失败工具卡带 `CardToolRetry`（“重试工具”）：同参数重跑该次调用，旧 tool 结果被替换，写工具仍走批准/偏好；外部 UI 用 `agent/ui_command { action: "retry", call_id }` 触发同一路径。
- “设置”弹窗写 `EditorSettings` 的 `agent/llm/{endpoint,model,max_steps,context_tokens,vision_mode,max_images_per_step,api_key}`；启动时 `AgentHost::_load_llm_settings()` 读回。视觉开关为 `auto/always/never`，控制工具截图是否发给模型；每步图片预算为 0–8，0 表示不发图。key 只落在本机编辑器配置，不进仓库，`llm_describe()` 仍只回 `api_key_set`。

## 3. Problems

- `扫描当前场景脚本` 实际扫描工程根下最多 128 个 `.gd`（跳过 `.godot`、`.git`、`addons`），避免“没打开场景就没诊断”。
- 每条诊断渲染为可点击的 `path:line`；点击后 `EditorInterface::edit_script`，再用当前 `ScriptEditorBase::get_edited_resource()` 回读路径确认真的跳到了目标，失败显示“跳转失败”。
- 扫描是同步的；128 个文件是上限，超过后不再深入，避免一次点击冻结编辑器数秒。

## 4. Diff

1. 粘贴 unified diff，点“预览”：`workspace.apply_patch` + `dry_run=true`，只显示文件、`+/-` 行与逐行颜色，不写盘。
2. “拒绝”：清掉待定补丁，磁盘不动。
3. “接受”：同一段 patch 以 `confirm=true` 再走一次 dispatcher；写盘成功才显示“已接受并写盘”，失败保留待定状态并显示错误码。
4. 预览通过但补丁已应用时显示“此前已应用”，不重复写。

Diff 不绕过确认门，也不缓存工具结果；接受时重新做一次完整校验，文件在预览后被改动会返回 `conflict`。

## 5. 验收

`tests/g6_workbench.py` 起本地 mock SSE（每个分片间隔 60 ms），编辑器 `--editor --headless --agent-allow-danger`，GDScript 探针从真实控件触发：

| 组 | 断言 |
|---|---|
| 结构 | Dock 存在、8 个 Tab 名称（Chat/Agents/Approvals/Resources/Tasks/Activity/Problems/Diff）、Chat/Agents/Problems/Diff 控件齐全、G72 批准栏与权限下拉、G73 会话选择器存在 |
| Chat | 配置成功、观察到 `streaming`、流式期间至少 5 帧继续跑、流式正文已显示、最终 `done`、1 次工具调用、最终正文含 `G6_CHAT_OK`、工具行 `workspace_read` |
| Agents | 第 2 个 Tab、空态“当前会话没有子代理。”、列表 0 项、取消按钮存在且可聚焦；动态子代理由 G150 覆盖 |
| Activity | 出现 `workspace.read` 调用 |
| Problems | 扫到 `g6_bad.gd` 语法错误、计数含 `error`、点击后状态“已跳转”、当前脚本路径等于 `res://g6_patch_target.gd` |
| Diff | 预览不写盘、出现 `+var gamma`、拒绝后文件无变化、接受后文件含 `var gamma := "new"` |

最近一轮：

| 项 | 值 |
|---|---|
| 日志 | `%TEMP%\g6-workbench-a8wg2jyz\g6.log` |
| 断言 | 69 项 PASS |
| 失败 | `G6_FAILURES=0` |
| 结论 | `G6_RESULT=PASS` |
| 回归 | G149 / G5 / G7 / G72 PASS；G150 的 Agents 动态断言 PASS |

## 6. 已知边界

- Chat 仍是“一问一答 + 工具循环”，没有多轮分支、附件、图片内容块；`vision_mode` 尚未真正发送 `image_url`。
- 工具执行在主线程；Diff 接受与 Problems 扫描是同步调用。聊天流本身不阻塞，但一次大 patch/大扫描会占一帧以上。
- Problems 只扫描 128 个 `.gd`，不含 `.tscn` 内联脚本与 C#。
- 设置保存到本机 `EditorSettings`，不是项目文件；换机器需要重新填 key。
