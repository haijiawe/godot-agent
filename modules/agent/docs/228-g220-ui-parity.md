# G220：G198 五屏 UI 偏差收口

> 状态：已实现并通过真机验收；G198 设计稿的四组偏差已落到真实引擎 UI。
>
> 目标文件：`engine/modules/agent/ui/agent_dock.cpp`、`agent_dock.h`（与 `D:\godot-master\godot-master` 同硬链接）。

## 1. 背景

G198 的五屏设计稿已经定了“对话常驻 + 上下文进入”的模型，但 G218 的真实截图仍能看到四处明显偏差：

1. 审阅页还是左右分栏：左侧文件列表、右侧 diff。
2. 审批还是输入框上方的底部条，直接摊原始 patch 参数和四个按钮。
3. 历史抽屉只有一排会话按钮，没有分组、时间和清空已结束。
4. 权限三档文案已经对了，但“全部允许”没有二次确认，“只读锁定”还留在主档位菜单里。

G220 按设计稿把这四处收口，不改变底层工具/审批协议。

## 2. 实现

### 2.1 审阅页：窄栏单列

- `ReviewSplit` 仍是 `HSplitContainer` 且保留两个子节点，兼容 G166 的旧节点契约；但 `ReviewFilePane` 默认隐藏，`ReviewDiffPane` 占满宽度。
- 新增 `ReviewBanner` / `ReviewBannerTitle` / `ReviewStatus`：
  - 空改动：`本会话改动` + `本会话还没有写入文件。`
  - 有待审：`N 个工具调用等待批准`
  - 详情：`N 个文件 · +X −Y · 撤销点已创建`
- 新增 `ReviewFileScroll` / `ReviewFileBar`，从隐藏的 `ReviewFiles` 数据生成横向文件 chip；chip 仍可选中并驱动 `ReviewDiffPane`。
- 手动补丁输入收进 `ReviewManualPatch`，默认折叠，由 `DiffManualToggle` 展开；真实 diff 仍是 `DiffLog`。
- 底部固定 `ReviewBack` / `ReviewRevert` / `ReviewKeep`。

### 2.2 审批：对话内卡片

- 旧 `ApprovalCard` 保留在 `ChatMain` 下但始终隐藏，避免破坏 G166 的父节点断言；主界面改用 `ChatCardsMargin` 下的 `ChatApprovalCard`。
- 新卡片节点：
  - `ChatApprovalTitle`：`等待你的批准`
  - `ChatApprovalMeta`：`写入 1 个文件 · main.gd · +1 −0 · 撤销点已创建`
  - `ChatApprovalDetail`：暂存/批准前不执行/超时语义
  - `ChatApprovalAllow`（允许一次）/ `ChatApprovalAllowAlways`（总是允许）/ `ChatApprovalReject`（拒绝）
- `_approval_summary()` 从 `tool` / `path` / `files` / `operations` / `patch` / `content` 推导动作、文件数、首个文件名和增删行；patch 的 `+++ b/` 也参与文件名与文件数解析。
- 卡片 `SIZE_SHRINK_BEGIN`，不再把整块对话区撑满。

### 2.3 历史抽屉：分组、元信息、清空

- 抽屉最小高度 `Size2(400, 420)`，宽度仍 460；headful 下为全高。
- `_render_chat_list()` 按 `updated` 的本地日期分为 `今天 / 昨天 / 更早`。
- 每行两段：标题；`HH:MM · N 条消息 · M 次审批`，运行中追加 `运行中`。
- 新增 `ChatHistoryFooter` / `ChatHistoryClearDone`（清空已结束）和 `ChatClearFinishedDialog`。
- `_open_clear_finished_chats()` / `_apply_clear_finished_chats()` 跳过当前会话与 busy 会话，确认后逐个 `llm_delete_chat`，并回报删除数量。

### 2.4 权限：二次确认与只读入口

- `AgentTierPopup` 只留 3 项：`始终询问 / 自动审批 / 全部允许`。
- `只读锁定` 移到顶栏 `AgentHeaderMorePopup`，菜单 id=10，走 `_select_tier(0)`。
- 新增 `FullTierDialog`：选择“全部允许”先弹确认，文案说明“智能体将不再为写场景、改脚本或运行游戏弹确认”；确认后才 `_apply_tier(3)`。
- 默认档位仍由 host 决定；G166 夹具初始为 `danger`（自动审批），未改默认值。

## 3. 真机证据

截图目录：`docs/evidence/g220/`

| 文件 | 证明 |
|---|---|
| `chat.png` | 对话空态、上下文条、输入工具栏 |
| `approval.png` | 对话内审批卡、三按钮、文件数/文件名/增删行/撤销点 |
| `review.png` | 审阅页空改动单列状态 |
| `review-changed.png` | 审阅页非空：横幅、横向文件 chip、全宽真实 diff、底部动作 |
| `history.png` | 历史抽屉：分组、时间/消息数、底部“清空已结束” |
| `preference.png` | 审批偏好弹窗 380×240 |
| `workbench.png` / `workbench-team.png` | 工作台单列与班组两列 |

## 4. 验证

- 构建：`scons platform=windows target=editor accesskit=no d3d12=no module_agenthost_enabled=no module_agent_enabled=yes -j6`，`EXIT=0`。
- G166 headless：`G166_CHECKS=103`，无 FAIL。
- G166 headful：`G166_CHECKS=109`，无 FAIL；截图全部保存。
- G72 审批：`G72_RESULT=PASS`（新卡片允许一次/拒绝路径）。
- G73 聊天/多会话/审批收件箱：`G73_RESULT=PASS`（`tray_open_approval_row` 已改为查找 `ChatApprovalAllow`）。
- G75 卡片：`G75_RESULT=PASS`。
- G6 Workbench：`G6_RESULT=PASS`。
- `tools/check.py`：`checks: OK`（123 tools / 12 capabilities / 173 Python files）。
- G166 新增 `tier_full_confirm_present` / `tier_full_waits_for_confirm` / `tier_full_confirmed`，证明“全部允许”在确认前不生效、确认后 tier 变为 `full`。

## 5. 已知边界

1. **staged apply 已覆盖文本补丁，不是所有写工具**：G221 补了 `应用 N 个文件`；G222 进一步把 `workspace.apply_patch` 改为会话级 overlay，用户点“应用”前项目文件不变，撤销只丢弃 overlay。G227 把 `workspace.batch` 的 UTF-8 文本 `write` 也接入 overlay；G229 又把文本文件的 `copy/move/delete` 接入 overlay；G230 把 `project.create` 的三份文本文件与文本 `resource.save` 接入 overlay。`mkdir`、二进制/压缩资源、`scene.save` 等仍直接写盘，不能对外说所有写工具都已 staging。
2. **历史“清空已结束”暂无自动化用例**：代码路径已实现，G166 只验证按钮存在；真实删除仍由 host 的 `llm_delete_chat` 语义保证。
3. **“全部允许”确认框没有单独截图**：由 G166 的三条断言覆盖逻辑；视觉样式复用 `ConfirmationDialog`。
4. **headful 启动偶发 `4294967295`**：G72/G166 首跑出现过，重试即过；与 G219 记录的外部 `Stop-Process`/`.NET Process.Kill()` 同类，不是本次 UI 改动引入。

## 6. 变更文件

- `engine/modules/agent/ui/agent_dock.cpp`
- `engine/modules/agent/ui/agent_dock.h`
- `tests/fixtures/g166-workbench-layout/addons/g166_probe/plugin.gd`
- `tests/fixtures/g73-project/addons/g73_probe/plugin.gd`
- `tests/g166_workbench_layout.py`
- `docs/evidence/g220/*.png`、`layout.log`
- 本文件与 `docs/INDEX.md`
