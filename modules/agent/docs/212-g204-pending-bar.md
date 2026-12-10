# G204 待审文件条

## 1. 结论

G203 之后，聊天页已经有一条固定的底部状态条；但“本轮写了哪些文件”仍只以 `改动 1 个文件有改动 main.gd 审阅` 的形式出现，缺少设计稿里的行数变化和“保留”动作。

G204 把 `ChatChangesBar` 做成对话区与输入区之间的待审条：

1. 主文案从“N 个文件有改动”改为 `N 个文件待审`；
2. 详情显示第一个写入文件与 `+N −M`，多文件时显示 `path 等 N 个`；
3. `审阅` 仍打开审阅页；
4. 新增 `全部保留`：确认本轮改动已经保留，隐藏待审条；之后同一批改动不再反复出现；
5. 新的写入会改变签名，待审条重新出现。

## 2. 界面

```text
ChatMain
├─ GameContextBar
├─ ChatBodyScroll
├─ ChatChangesBar (34 px, 有写入时显示)
│  └─ ChatChangesRow
│     ├─ 待审
│     ├─ ChatChangesLabel    1 个文件待审
│     ├─ ChatChangesDetail   main.gd  +1 −0
│     ├─ ChatChangesReview   审阅
│     └─ ChatChangesKeepAll  全部保留
├─ PendingChangesBar
├─ ChatTeamStrip
├─ ChatComposer
└─ ChatStatusBar
```

`ChatChangesBar` 与 `PendingChangesBar` 仍分开：前者是本会话已落盘改动的摘要，后者是“手动补丁预览尚未写盘”的临时动作条。两者同时出现的概率很低，但把“已写入”和“待写盘”混成一个状态会误导用户。

## 3. 代码位置

- `engine/modules/agent/ui/agent_dock.cpp`
  - `_render_resources()`：收集写入签名、首个文件的 `added/removed`，更新 `ChatChangesLabel` / `ChatChangesDetail`，按签名决定是否重新显示。
  - `_acknowledge_changes()`：`全部保留` 的动作，隐藏待审条并写一条状态提示。
  - `AgentDock()`：新增 `ChatChangesKeepAll`。
- `engine/modules/agent/ui/agent_dock.h`
  - 新增 `changes_keep`、`changes_ack_signature`、`changes_acknowledged` 与 `_acknowledge_changes()`。
- `tests/fixtures/g126-project/addons/g126_probe/plugin.gd`
  - G200 真实写入后切回聊天页，断言待审条可见、文案/详情正确、`全部保留` 存在；按下后断言条隐藏。
  - 新增 `--g204-shot=` 聊天页截图。
- `tests/g200_review_diff.py`：新增 `--g204-shot` 参数。
- `tests/g126_plan_repair.py`：`REVIEW_DIFF_MARKERS` 增加 G204 的五个断言。

## 4. 验证

| 项目 | 结果 |
|---|---|
| 构建 | `scons: done building targets`，EXIT=0 |
| G200 + G204 真窗口 | `G200_RESULT=PASS`，新增 `changes_bar_visible/label/detail/keep_present/keep_hides` 全通过 |
| 截图 | `docs/evidence/g204/pending-bar.png`：`待审 1 个文件待审 main.gd +1 −0 审阅 全部保留` |
| 回归 | G166 83、G75、G201、G126、G133 通过 |
| 仓库校验 | `tools/check.py` 通过（提交前执行） |

## 5. 限制

- 没有加“全部撤销”：当前写入已经落盘，批量撤销必须接入 `UndoRedo` 事务或写入前基线恢复；先放一个空按钮比暂时不显示更糟。
- `全部保留` 是“确认保留/收起待审条”，不改变文件内容；真正的审阅仍在审阅页。
- 待审条只统计 `action=write` 的资源；手动补丁预览仍由 `PendingChangesBar` 单独处理。
- 多文件时详情只显示第一个文件的 `+N −M`，其余文件在审阅页逐个查看。
