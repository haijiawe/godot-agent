# G213：工作台任务卡收敛与卡片状态可见

## 结论

G213 把工作台任务卡从“标题 + 4 行步骤”压成“标题 + 下一步 + 进度条”，步骤列表改为 `步骤` 按钮展开；同时修复 `当前任务 / 当前班组 / 任务队列` 三张卡片右侧状态被 HBox 挤成 0 宽的问题。G211 增至 39 项 PASS，G166 96 项 PASS，`tools/check.py` OK。

## 根因

`make_workbench_card()` 给状态标签设置 `clip_text=true` 和 `OVERRUN_TRIM_ELLIPSIS`，但没有最小宽度。标题标签是 `SIZE_EXPAND_FILL`，HBox 分配时把状态压缩到 0 宽，文本仍在、节点也 `visible`，截图里却完全看不到。G210 的会话标题是同一个机制：`clip_text` 让 Label 的最小宽度只报字形宽度，省略号裁剪后变成空字形。

修复是给卡片状态统一 `custom_minimum_size = 88 px` + `SIZE_SHRINK_END`。三张卡片的真实文本现在都能看到：`执行中 · 2/4 步`、`运行 1`、`排队 12`。

## 任务卡

- 默认只显示任务标题和 `下一步：s3 搭建场景结构`，高度从 5 行降到 3 行。
- 卡片头新增 `WorkbenchTaskSteps`，文本在 `步骤 / 收起` 间切换；展开后显示最多 12 步，状态图标沿用 `✓ / → / ! / ·`。
- 没有任务或没有步骤时按钮隐藏，不留下空按钮。
- `WorkbenchNextAction` 的建议来源不变，仍取第一个非完成步骤的 `intent`。

## 底部状态

`WorkbenchFooterHint` 从固定文案改为实时摘要：

```text
运行 0 · 排队 12 · 自动续跑关
```

空团队时仍显示“团队状态来自当前会话；返回对话可继续追加目标。”，避免底部出现无意义的 0。

## 验证

- G211：39 项 PASS。新增 `task_status_visible`（状态宽度 ≥80 px 且含 `2/4`）、`task_steps_toggle`、`task_steps_expanded`、`task_steps_collapsed`、`footer_status_real`；截图改在 headful 下、折叠态、等待 4 帧后保存。
- G166：96 项 PASS。
- `tools/check.py`：OK。

截图：`docs/evidence/g211/workbench.png`、`docs/evidence/g211/workbench-team.png`。

## 边界

- 步骤展开状态不在会话间持久化，切换任务后保持上一次展开/收起选择。
- `步骤` 按钮只有 8 px 文本和平面样式，可点击区域仍偏小；没有做整行点击。
- 状态最小宽度固定 88 px，翻译成更长的状态词会被省略号截断；当前中文状态都够用。
