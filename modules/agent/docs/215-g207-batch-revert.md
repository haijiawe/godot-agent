# G207 批量撤销、固定审批卡与工具组行收敛

## 目标

把 G204 待审条里空着的“全部撤销”做成真实可用的文件级恢复，同时修掉两处和 `agent-cockpit-v4` 设计稿不一致的地方：

1. 审批卡固定在输入区上方，不再随对话滚走；
2. 工具组展开后每行只保留结果与重试，不再重复“活动”按钮。

范围仍只限 Agent 窗口内部，不动 `AgentHost` 协议和编辑器主界面。

## 批量撤销

### 数据

`LlmAgent` 新增两组内存状态：

| 状态 | 写入时机 | 内容 |
|---|---|---|
| `resource_baselines` | 写工具调用前 | 每个路径最早一次写入前的 `exists` / `text` / `text_supported` |
| `resource_after` | 写工具成功后 | 工具写完后的 `exists` / `text` / `text_supported` |
| `resource_reverted` | 撤销成功后 | 已恢复的路径；`resources()` 给这些条目加 `reverted=true` |

`resource_baselines` 仍保留“最早基线”，同一路径多次写入不会被后一次覆盖；新的写入会清掉该路径的 `resource_reverted` 标记，让文件重新回到待审集合。

### 恢复规则

`LlmAgent::revert_writes()` 遍历基线，逐路径判断：

| 情况 | 行为 | `reason` |
|---|---|---|
| 基线不存在 | 跳过 | `no_baseline` |
| 不是文本文件 | 跳过 | `binary` |
| 没有写后状态 | 跳过 | `no_written_state` |
| 当前磁盘内容 ≠ 写后状态 | 跳过，避免覆盖用户之后的修改 | `changed_after_write` |
| 写入前文件存在 | 用基线文本覆盖 | — |
| 写入前文件不存在 | 删除 Agent 新建的文件 | — |
| 写盘/删除失败 | 计入失败 | `write_failed` |

返回：

```json
{"ok": true, "reverted": 2, "skipped": 0, "failed": 0, "files": []}
```

`ok` 只在 `failed == 0 && skipped == 0` 时为真；部分成功仍会返回 `reverted` 数量，UI 用它显示“已撤销 N 个，M 个跳过”。`resources()` 对 `resource_reverted` 路径不再计算 diff，直接返回 `reverted=true`；`_render_resources()` 跳过这些写入项，所以全部撤销后待审条会自动隐藏，审阅文件列表也不再显示已恢复文件。

`AgentHost::llm_revert_writes()` 只做委托，不复制恢复逻辑。

### UI

`ChatChangesBar` 新增 `ChatChangesRevertAll`：

- 文案 `全部撤销`，红色文字，flat 按钮；
- tooltip：`把本会话写入的文件恢复到写入前；写入后又改过的文件会跳过`；
- `changes_revert` / `changes_keep` 在 `written == 0` 时同时禁用；
- 点击调用 `host->llm_revert_writes()`，重置资源签名后重新渲染，并在底部状态条显示：
  - 全部成功：`已撤销 N 个文件，恢复到本轮写入前。`
  - 部分成功：`已撤销 N 个文件；M 个跳过（写入后又被修改或不是文本），仍留在待审条。`
  - 全部跳过：`没有文件被撤销；M 个跳过（写入后又被修改、不是文本，或没有写入前基线）。`

## 审批卡固定

`ApprovalCard` 和 `ApprovalBatchRow` 的父节点从 `chat_body` 改为 `chat_main`：

```text
ChatMain
├─ ChatBodyScroll
│  └─ ChatBody
│     └─ ChatCards
├─ ApprovalCard        ← 固定在输入区上方
├─ ApprovalBatchRow
├─ ChatChangesBar
├─ ChatComposer
└─ ChatStatusBar
```

审批出现时不再把正文顶走；G206 的“审批卡随内容滚动”限制随之取消。

## 工具组行收敛

`_render_tool_group()` 删除每行 `CardLocate` / `活动`：

- 工具组仍有一个 `展开 / 收起`；
- 每行点击仍打开 `CardDetails` 原详情；
- 失败行仍保留 `CardToolRetry`；
- 单工具卡不在工具组内，保留原有定位行为。

## 验证

| 项 | 结果 |
|---|---|
| 构建 | `scons: done building targets` |
| G200 + `--g207-revert` | PASS：真实恢复 `main.gd`、删除新建文件、跳过用户改过的文件、按钮禁用与待审条隐藏 |
| G166 | `G166_CHECKS=86`：新增 `g207_approval_pinned`、`g207_revert_button_present` |
| G201 | PASS：跨回合工具组、展开详情、失败重试未受行收敛影响 |
| G75 / G126 / G133 | PASS |
| `tools/check.py` | `123 tools, 12 capabilities`，172 files，OK |

证据：

- `docs/evidence/g207/batch-revert.png`：真实待审条，含 `全部撤销` / `全部保留`；工具组已是“写入补丁 / 读取文件”两行，无活动按钮。
- `docs/evidence/g207/review-diff.png`：同一轮的审阅差异页。

## 已知限制

- 仍是文件级恢复，不是编辑器 `UndoRedo` 事务栈；不会恢复编辑器内存里的未保存缓冲区。
- 基线只存在当前 `LlmAgent` 内存中，重启或载入历史会话后旧写入没有基线，只能跳过。
- `resource_reverted` 使用资源路径精确匹配；`res://main.gd` 与相对 `main.gd` 的归一化未单独覆盖。
- 恢复文件后没有主动调用 `EditorFileSystem::scan_changes()`；已打开脚本要等编辑器下次扫描/焦点切换才刷新。
- 二进制文件、没有写后状态的路径一律跳过，不尝试恢复。
- 部分成功后跳过的文件仍留在待审条，需要用户手动处理。
