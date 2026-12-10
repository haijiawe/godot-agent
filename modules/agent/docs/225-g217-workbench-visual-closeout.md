# G217：工作台视觉收口

## 结论

G217 把工作台从“功能已通但仍是多张带边框卡片”的形态，收口到 `agent-cockpit-v4/04-work.png` 的单列工作线：摘要卡 + 无边框班组/队列/活动分组，队列和活动改成可点行项，下一步卡横向单行。G211 48 项 PASS，G166 98 项 PASS，G6 PASS，G72 PASS。

## 五项视觉缺口

| 缺口 | 处理 |
|---|---|
| 多张带边框卡片 | 只有任务摘要保留 `PanelContainer` 边框；班组、队列、活动改为 `VBoxContainer` 无边框分组，标题、计数、操作仍用原节点名 |
| 队列/活动是 RichText 文本 | 新增 `WorkbenchQueueRows` / `WorkbenchActivityRows`，每条任务/调用一行 `Button`：状态点 + 标题/元信息 + 右对齐时间；点击行打开 `WorkbenchRowDetails` 查看原始 JSON |
| 顶部缺说明行和更多菜单 | header 增加 `WorkbenchScopeHint` 说明行与 `WorkbenchMore` 菜单（历史、刷新、回到对话） |
| 字号/对比度偏弱 | 摘要标题 11 px、正文 10 px；分组标题 11 px；行标题 10 px、元信息/时间 9 px；成员名 10 px |
| 下一步卡标题 | `WorkbenchNextTitle` 从“下一步建议”改为“下一步”，卡内改为标题、建议、运行按钮同一横排 |

## 行项与兼容

旧的 `WorkbenchQueueCardLog` / `WorkbenchActivityCardLog` 仍保留，但只作为隐藏文本镜像，G211 旧断言继续可读；真正可见的是 `WorkbenchQueueRows` / `WorkbenchActivityRows` 里的 `Button` 行。每行内用 `HBoxContainer` 布局状态点、两行正文和右对齐时间，行本身可聚焦、可点击。

任务摘要卡在折叠态增加 `共 N 步 · 已完成 M` 的次要行；展开步骤时仍显示完整步骤列表。任务卡日志、班组空态、下一步日志去掉 RichTextLabel 默认底板，避免摘要卡里出现第二层深色方框。

## 验证

- `python tests/g211_workbench_data.py ... --headful --shot ...`：`G211_CHECKS=48`，新增 `next_title_real`、`workbench_more_menu`、`queue_row_real`、`queue_row_click`、`activity_row_real`。
- `python tests/g166_workbench_layout.py ... --headful`：`G166_CHECKS=98`。
- `python tests/g6_workbench.py ...`：`G6_RESULT=PASS`。
- `python tests/g72_approval.py ... --shot ...`：`G72_RESULT=PASS`。
- `python tools/check.py`：`checks: OK`。

截图：`docs/evidence/g211/workbench.png`、`docs/evidence/g211/workbench-team.png`。

## 边界

- 队列行时间使用 `_elapsed_label()` 的“N 秒/N 分钟/N 小时”，不是设计稿的 `mm:ss` 绝对时钟；在长时间队列里更易读。
- 班组无真实子代理时仍显示“0 人运行 + 队列已暂停/可用角色”，不会用角色名伪造成员行。
- 行项点击只展示当前任务/调用 JSON；没有做定位到场景节点或重试入口。
