# G199：Agent 窗口内部布局重写

> 状态：第一轮激进重写已完成；本轮继续把默认对话页对齐设计稿。
> 设计依据见 [206-g198-agent-mainstream-layout.md](206-g198-agent-mainstream-layout.md) 的 §12–§13。
> 范围：只改 `AgentDock` 内部布局与展示文案；不改 `AgentHost` 协议、工具注册和审批语义。

## 1. 为什么重写

G197 的四个一级工作区被用户否决：页签太多、像设置面板、和大厂通用聊天布局不一致。
G198 确定“对话常驻、次要视图收进会话级动作”；G199 又按用户给的两张参照图，把权限、
模型和待审文件汇总收进输入区。用户明确说“可以激进一点”，因此直接替换旧 8 页签的视觉骨架，
而不是给旧面板换皮。第一轮落地后用户指出实际界面仍不像设计稿，本轮补齐默认对话页的
会话头第二行、任务步骤条、团队运行条、文件改动详情和两行输入区。

## 2. 实际改动

| 区域 | 之前 | 现在 |
|---|---|---|
| 顶栏 | 品牌 + kicker + 工具数 + 四档权限 | 44–54px 两行：上行 `☰` 历史、`＋` 新会话、会话标题、右侧状态、`⚙`、`⋯`；第二行当前场景与文件改动摘要 |
| 上下文条 | 两行文字 + 六个常驻动作按钮 | G202 改为 32px 单行三枚 chips（场景/选中/脚本）+ 带入 `+`、刷新；六个动作收进输入区 `/ 动作` 菜单，不再常驻占一行 |
| 一级导航 | 8 个同权按钮 `对话/团队/审批/资源/任务/活动/问题/差异` | 节点保留给自动化，视觉隐藏；团队、审阅、问题、上下文、原文进 `⋯` 菜单 |
| 会话历史 | 常驻横向 `ChatSidebar`，切页后不可见 | 真实左侧覆盖抽屉：460px、遮罩、关闭按钮、搜索、改名/删除、新建、会话列表；`☰` 打开，点遮罩/Esc 关闭，选会话后自动关闭 |
| 权限 | 顶栏 `只读/可写/危险/全权` 四档 | 输入框工具栏三档结果语言：`始终询问 / 自动审批 / 全部允许`；`只读锁定` 在分隔线后的高级项 |
| 模型 | 输入框上方单独一行 | 收进输入框工具栏，和权限、发送同一行 |
| 输入区 | 单行 `LineEdit` + 动作行 | 两行 `TextEdit`，`Enter` 发送、`Shift+Enter` 换行；工具栏 `@ 上下文`、`/ 动作`、权限、模型、取消、发送；底部快捷键提示 |
| 任务卡 | 计划卡只有文本列表 | 计划卡显示步骤节点、完成进度条和验收计数；完整文本仍可从“详情”查看 |
| 团队条 | 只在标题行显示 `团队 N·运行 N` | 团队活跃时在输入区上方出现整行 `团队协作中·N 名成员·运行 N·排队 N`，可打开团队工作台 |
| 审批卡 | 一行文字 + 按钮，贴在正文底部 | 独立琥珀色 `ApprovalCard`，等待批准时出现，保留允许/总是允许/拒绝/总是拒绝 |
| 改动汇总 | 只有 `N 个文件有改动` | 增加首个改动文件路径（`res://` 缩短为相对路径）；仍不伪造批量撤销 |
| 审阅页 | `差异` 页只有手动粘贴补丁 | `审阅变更`：左右分栏，左侧本会话写入/修改文件与选中路径，右侧真实逐行 diff（行号、红绿增删、上下文）；底部保留手动补丁预览/接受/拒绝，双击文件定位。基线缺失、二进制或过大时显式说明，不伪造差异。详见 `208-g200-review-diff.md` |
| 待审栏 | 无 | `PendingChangesBar` 仍只接手动补丁预览，仅在有真实补丁等待接受/拒绝时出现，提供 `全部撤销 / 全部保留` |

### 权限档位映射

内部枚举不变，只改展示语言：

| 内部档位 | 展示文案 | 含义 |
|---|---|---|
| `write` | 始终询问 | 改场景、写脚本等写入前询问；读取自动执行 |
| `danger` | 自动审批 | 只对高风险操作询问；常规改动自动执行 |
| `full` | 全部允许 | 不再弹确认；只建议用于受控本地工程 |
| `read-only` | 只读锁定 | 只能读取；写入与运行控制不可用 |

G188 的默认档位没有改：交互式编辑器仍是 `write`，所以首次打开显示
`始终询问`；G166 夹具以 `--agent-allow-danger` 启动，显示 `自动审批`。
这样保留了安全默认，没有为了贴近参考截图把默认权限放大。

## 3. 代码位置

- `engine/modules/agent/ui/agent_dock.cpp`
  - 顶栏、导航隐藏、会话头第二行、输入工具栏、`/ 动作`、改动汇总、待审栏、团队条：`AgentDock::AgentDock()`。
  - 两行输入与 Enter 发送：`AgentComposerInput`、`_insert_composer_text()`、`_insert_action_prompt()`。
  - 任务卡步骤与进度：`_render_cards()` 的 `kind == "plan"` 分支。
  - 团队条数据：`_refresh_chat_team_strip()`，由 `_render_chat()` 刷新。
  - 历史抽屉：`history_overlay` / `history_scrim` / `history_drawer` / `history_scroll` /
    `history_list`；`_toggle_chat_history()`、`_close_chat_history()`、
    `_on_history_scrim_input()`、`_select_chat_by_id()`、`_render_chat_list()`。
  - 上下文条：`_make_context_chip()`、`GameContextScene/Selection/Script`、
    `GameContextAdd`、`GameContextRefresh`；`_refresh_game_context()` 同时刷新
    chips 和隐藏的 `GameContextDetail`（供 `_game_context_block()` 复制到输入框）。
  - 六个游戏开发动作：`ChatActionMenu` 的六个 `id_pressed`，统一交给
    `_on_game_action()` 填充输入框，不再常驻按钮行。
  - 审阅页：`ReviewSplit`（左 `ReviewFilePane` / 右 `ReviewDiffPane`）、`ReviewStatus` /
    `ReviewFiles` / `ReviewSelected`、`_select_review_file()`、`_render_review_diff()`、
    `_open_review_file()`；`_render_resources()` 同时刷新资源页、改动汇总和审阅文件列表。
  - 真实 diff 基线：`llm_agent.cpp` 的 `_capture_write_baselines()`、`_build_line_diff()`、
    `resources()` 的写入条目注解。
  - 权限：`_tier_label()`、`_refresh_tier_button()`、`_select_tier()`。
  - 待审栏：`_set_diff_buttons_enabled()`、`_accept_diff()`、`_reject_diff()`。
  - 审批卡：`ApprovalCard` / `ApprovalRow`，由 `_render_chat()` 按是否有待批准调用切换可见性。
- `engine/modules/agent/ui/agent_dock.h`：会话头第二行、两行输入、团队条、改动详情成员与动作声明。
- `tests/fixtures/g166-workbench-layout/addons/g166_probe/plugin.gd`：G199 断言
  （顶栏高度、会话标题、会话头第二行、两行输入、`/ 动作`、快捷键提示、改动详情、
  团队条、导航视觉隐藏、历史抽屉几何与列表、审阅左右分栏与选中路径、工具栏归属、
  模型可见宽度、改动/待审栏默认隐藏），并把权限菜单期望改为三档 + 只读高级项。
- `tests/g166_workbench_layout.py`：`REQUIRED` 增加 G199 断言，新增
  `--shot-history` 与 `--shot-review` 证据选项。
- `tests/fixtures/g168-chat-context`、`g179-artifact-drop`、`g6-project`：`ChatInput`
  类型从 `LineEdit` 改为 `TextEdit`，并改用 `set_caret_column()`。

## 4. 验证

构建：

```powershell
cd D:\godot-master\godot-master
uvx --from scons --with zstandard scons platform=windows target=editor `
  accesskit=no d3d12=no module_agenthost_enabled=no module_agent_enabled=yes -j6
```

结果：`scons: done building targets`，`EXIT=0`。

真窗口布局回归：

```powershell
python tests\g166_workbench_layout.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe `
  --headful --keep --timeout 180 `
  --shot-chat docs\evidence\g199\chat.png `
  --shot-history docs\evidence\g199\history.png `
  --shot-review docs\evidence\g199\review.png
```

结果：`G166_CHECKS=80`，退出码 0。证据截图：

- `docs/evidence/g199/chat.png`：默认对话页。
- `docs/evidence/g199/history.png`：真实左侧历史抽屉（列表、搜索、改名/删除、角色）。
- `docs/evidence/g199/review.png`：`审阅变更` 页，左右分栏（左侧文件与选中路径，右侧补丁预览）。

真实差异回归（G200，确定性 SSE + 真实 `workspace.apply_patch`）：

```powershell
python tests\g200_review_diff.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe `
  --headful --timeout 240 `
  --shot docs\evidence\g199\review-diff.png
```

结果：`G200_RESULT=PASS`。左侧显示 `main.gd +1 −0`，右侧行号中新增行带 `+`，空行保留行号。
证据：`docs/evidence/g199/review-diff.png`。详细断言见 `208-g200-review-diff.md`。

相关回归：`G133_RESULT=PASS`（资源列表）、`G126_RESULT=PASS`（补丁修复流程）。

默认权限回归：

```powershell
python tests\g188_default_tier.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe
```

结果：`G188_WRITE_PASS`、`G188_READ-ONLY_PASS`。

仓库校验：

```powershell
python tools\check.py
```

结果：`tool-contracts: OK (123 tools, 12 capabilities)`、
`python syntax: OK (171 files)`、`checks: OK`。

## 5. 尚未完成

这一轮把默认对话页的会话头、任务卡、团队条、改动汇总和输入区补齐了，下面几项仍是
后续工作，不应误报为已完成：

1. **审阅页的真实 diff 已落地，但还不是 Git 级审阅器**。现在写入前会捕获文本基线，审阅页显示行号、红绿增删和上下文；没有基线、二进制或过大文件会显式说明。尚未做 hunk 级接受/驳回、批量丢弃和历史会话的基线持久化，详见 `208-g200-review-diff.md`。
2. **工具卡已按“运行 N 个工具”分组（G201）**，同一助手回合的连续调用折叠成组，行内保留中文工具名、路径与状态，点击仍可打开详情；审批卡已有独立琥珀卡，但仍在正文下方而不是对话卡内部。卡片内审批按钮需要把现有 `ApprovalCard`/`ApprovalRow` 与卡片列表重新编排，留到下一轮。详见 `209-g201-tool-group.md`。
3. **`全部撤销 / 全部保留` 仍只作用于手动补丁预览**。聊天工具产生的已落盘改动
   不做“整批撤销”的假承诺；改动汇总条只负责把用户带到审阅页。
4. **工作台仍是旧 TabContainer 页面**。团队、审批、资源、任务、活动、问题仍可通过
   `⋯` 菜单进入，视觉上已去掉一级页签；设计稿的完整全宽工作台信息架构留到下一轮。

这些都不影响默认对话布局和已有工具/审批协议。
