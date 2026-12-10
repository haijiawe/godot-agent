# G169 Agent 侧窗：右侧贴边，不再用居中大窗

G168 解决了“团队页看不到对话上下文”，但用户仍认为右 dock 太窄：252×524 的 Workbench 里对话正文只剩一条缝，底部面板又“看着太难受”。用户明确否决底部方案，选择 **B：在编辑器右侧给 Agent 一个独立工作窗口**，要求“长还大一些”，上方对话、下方团队/审批/任务，输入框固定底部。G169 只改 `agent_dock.{h,cpp}` 与两个探针，不动 `AgentHost` 协议、工具面和能力位。

## 1. 窗口几何

`WorkbenchFloat` 从“居中大窗”改为“侧窗”：

- 宽度固定 `520`，限制在 `460..600`；高度取编辑器高度，限制在 `640..屏幕可用高度`。
- 优先放在编辑器右边缘之外 `+6 px`；屏幕右侧放不下时，贴屏幕可用区右边缘，覆盖检查器列，而不是把场景视口压成细条。
- 不主动缩窄编辑器窗口，也不保存/恢复主窗口尺寸；关闭侧窗时仍由 `EditorDockManager` 把 Dock 还给原右栏，避免“关了窗编辑器尺寸回不去”。
- 已浮动时再点“侧窗”只聚焦，不再强制最大化。

本机 1920×1080 实测：编辑器 `1910×981`，侧窗 `520×991 @ (1400,29)`；在更宽的屏幕上会自然落到编辑器右侧并排。

## 2. 内部结构

`WorkbenchSidecar` 插在 `ChatBodyScroll` 与 `ChatComposer` 之间，因此：

- 上方是可滚动的对话正文、工具卡、状态与审批；
- 中间是固定 190 px 高的 `WorkbenchSidecarTabs`，三页“团队 / 审批 / 任务”；
- 底部仍是原来的 `ChatComposer` 输入框，位置不变。

| 节点 | 内容 |
|---|---|
| `WorkbenchSidecarTeam` | `llm_subagents()` 的成员数、运行数、排队数；最多列 4 名成员的 `role · status · steps` |
| `WorkbenchSidecarApproval` | 复用 `approval_label` 的当前待审批文本；空时显示“没有待审批。” |
| `WorkbenchSidecarTask` | 复用 `task_status` 的任务文本；空时显示“没有运行中的任务。” |

侧窗只在 `DOCK_LAYOUT_FLOATING` 且当前是对话页时显示；切到团队/审批等完整页时隐藏，避免和完整页重复。`NOTIFICATION_ENTER_TREE` / `NOTIFICATION_VISIBILITY_CHANGED` 会重新判断可见性，`_open_workbench_window()` 打开后显式切回对话页并刷新一次摘要。

## 3. 本次修掉的索引 bug

第一版三个页签显示为 `WorkbenchSidecarTeam / 团队 / 审批`，标题整体错一位。原因不是 `set_tab_title()` 没调用，而是 `TabContainer` 的内容子节点索引包含内部 `TabBar`：`scroll->get_index()` 返回的是**子节点索引**，不是 tab 索引。改成 `set_tab_title(get_tab_count() - 1, title)` 后正常显示“团队 / 审批 / 任务”。

这类“容器内部子节点”与“逻辑索引”不一致的问题，和 `Tree` 的列索引、`ItemList` 的行索引一样，必须用容器自己的计数接口，不能拿 `get_index()` 代替。

## 4. 验收

夹具与驱动沿用 G168，新增侧窗断言；G166 的旧“大窗”断言改成侧窗断言。

G168（真实发送 + mock 回复）：

- `sidecar_visible`：`WorkbenchSidecar` 在浮动窗口内可见。
- `sidecar_window_wide`：浮动窗口宽度 ≥ 460。
- `sidecar_panel_wide`：侧窗面板宽度 > 300。
- `sidecar_right_edge`：侧窗右边缘贴住编辑器右边缘（不居中）。
- `sidecar_editor_height`：侧窗高度不低于编辑器高度 - 16 px。
- `sidecar_above_composer`：侧窗底部不高于 `ChatComposer` 顶部。
- 结果：`G168_FAILURES=0`、`G168_RESULT=PASS`、`G168_MESSAGES=3`，共 22 项 PASS。

G166（布局回归）：

- `float_button_present`：按钮文案改为“侧窗”。
- `float_window_sidecar`：浮动窗口 ≥ 460×600。
- `float_sidecar_visible`：侧窗可见且宽度 > 300。
- `float_window_right_edge` / `float_window_editor_height`：右边缘贴编辑器、高度接近编辑器全高。
- `float_sidecar_above_composer`：侧窗与输入框的上下关系正确。
- 结果：`G166_CHECKS=38`、`G166_FAILURES=0`、`G166_RESULT=PASS`。

构建：`BUILD_EXIT=0`（`D:\godot-master\godot-master`，`platform=windows target=editor accesskit=no d3d12=no module_agenthost_enabled=no module_agent_enabled=yes -j6`）。

证据：

- `docs/evidence/g169/workbench-team-context-float.png`：真实对话侧窗，520×991，上方对话、下方团队页签、底部输入框。
- `docs/evidence/g169/workbench-sidecar.png`：G166 空会话侧窗，520×991。
- `docs/evidence/g169/workbench-team-context.png`、`workbench-chat.png`、`workbench-team.png`：停靠态回归截图。
- `docs/evidence/g169/chat-context.log`、`layout.log`：两次运行日志。

## 5. 边界

- 侧窗是独立 OS 窗口，不是编辑器内部 dock；关闭后回到原右栏，不改变 dock 布局配置。
- 1920 宽屏幕上侧窗会覆盖检查器列；这是“给 Agent 更大工作面”的取舍，检查器仍可通过关闭侧窗恢复。
- 团队/审批/任务三页是摘要，不是完整工作台的替代；完整角色卡、历史与审批操作仍在原 8 页导航里。
- 不新增配置项；侧窗宽度先固定 520，后续需要再做成 `EditorSettings` 可调。
