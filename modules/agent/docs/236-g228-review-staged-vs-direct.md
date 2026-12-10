# G228：审阅页区分“暂存”和“已写入”

> 状态：已实现并验收。`LlmAgent::llm_resources()` 为每个待审写入项带 `staged`；审阅页按真实状态显示“改动暂存中 / 已写入磁盘 / N 暂存 + M 已写入”，应用按钮只对暂存文件说“应用”，直接写盘的文件说“保留”。

## 1. 问题

G223 只修了审批卡：`workspace.apply_patch` 说“批准后暂存”，其他工具说“批准后执行”。审阅页仍把 `llm_resources()` 里的所有 `write` 条目当成暂存：

- `workspace.batch` 的 `copy/move/delete`、`scene.save`、`resource.save` 等直接写盘工具，审阅状态仍显示“改动暂存中”（G229 已把文本 `copy/move/delete` 改为暂存；本句描述 G228 当时的缺口）；
- 底部按钮一律显示“应用 N 个文件”，但这些文件已经写入磁盘，点击只是清空待审账本；
- 审阅说明一律写“应用后才会写入项目文件，撤销只丢弃暂存”，对直接写盘工具是错的；
- 文件 tooltip 只显示工具和次数，用户无法在审阅列表里分辨哪些还没落盘。

G227 之后 batch 的 UTF-8 文本 `write` 已暂存，G228 当时 batch 的结构操作仍直接执行（G229 已把文本 `copy/move/delete` 也接入 overlay），混合场景下这个错误更明显。

## 2. 实现

### 2.1 `llm_resources()` 增加 `staged`

`engine/modules/agent/llm/llm_agent.cpp`：

- 每个 pending `write` 条目在计算 diff 时增加 `entry["staged"] = host->has_staged_file(session_id, path)`。
- 已应用/已撤销的条目仍走原来的 `applied` / `reverted` 分支，不改变清账语义。
- 该字段是审阅页唯一的状态来源，不再由 UI 根据工具名猜测。

### 2.2 审阅页按状态分档

`engine/modules/agent/ui/agent_dock.cpp`：

- `ReviewFiles` 的 metadata 增加 `staged`，tooltip 末尾显示“已暂存”或“已写入”。
- `ReviewStatus`：
  - 全部暂存：`N 个文件 · +A −R · 改动暂存中`；
  - 全部直接写入：`N 个文件 · +A −R · 已写入磁盘`；
  - 混合：`N 个文件 · +A −R · X 暂存 / Y 已写入`。
- `ReviewMeta`：
  - 全部暂存：`改动已暂存；应用后才会写入项目文件，撤销只丢弃暂存。`
  - 全部直接写入：`改动已直接写入项目文件；撤销会尝试恢复写入前内容，无法恢复时保留待审。`
  - 混合：`暂存改动应用后才写入项目文件；已写入的改动在磁盘上，撤销会尝试恢复写入前内容。`
  - 空态：`没有待审改动；应用或撤销后这里会清空。`
- `ReviewKeep`：
  - 全部暂存且 N=1 时保持 `应用 1 个文件`，兼容既有测试与设计稿；
  - 全部暂存且 N>1：`应用 N 个文件`；
  - 混合：`应用 X 个暂存文件`；
  - 全部直接写入：`保留 N 个已写入文件`。
- 对话页待审条的 tooltip 从“本会话已经写入的文件”改为“本会话触碰的文件；暂存改动需应用，已写入的改动可直接保留或尝试撤销”。

## 3. 验证

构建：

```text
scons platform=windows target=editor accesskit=no d3d12=no \
  module_agenthost_enabled=no module_agent_enabled=yes -j6
EXIT=0
```

G200 `review_diff` 新增：

- `review_staged_flag`：`main.gd` 的 `llm_resources()` 条目 `staged=true`；
- `review_ui_staged_meta`：`ReviewFiles` 的 `main.gd` metadata 带 `staged=true`。

G126 `batch` 新增：

- `batch_review_staged`：`workspace.batch` 文本写入的审阅条目 `staged=true`，同时 `batch_staged_disk_absent` 仍成立；
- `batch_direct_entry` / `batch_direct_not_staged`：同一会话再执行一次 `workspace.batch copy`（直接写盘），对应审阅条目存在且 `staged=false`，证明同一份 `llm_resources()` 中两种状态可以并存。

回归结果：

- G200：`G200_FAILURES=0`、`G200_RESULT=PASS`；
- G126 batch：PASS；
- G126 repair：PASS；
- G72：PASS；
- 既有 `ReviewKeep` 文案 `应用 1 个文件` 未变，G200 的 apply 分支仍通过。

## 4. 边界

1. 本次只改审阅页的状态表达和按钮文案，不改变 `keep_writes()` / `revert_writes()` 的执行语义。
2. 直接写盘工具的“撤销”仍走文件级 before/after 恢复；如果文件在写入后被用户或其他工具改动，会跳过并保留待审。二进制和无法恢复的写入只清账，不保证回滚。
3. 直接写盘工具的范围没有扩大：G228 时 `workspace.batch` 的结构操作、`scene.save`、`resource.save`、`project.create` 仍直接执行；G229 已把文本 `copy/move/delete` 改为暂存，`mkdir`、二进制操作、`scene.save`、`resource.save`、`project.create` 仍直接执行。
4. 审阅列表的“已写入”是当前会话快照，不代表文件系统事件；外部进程改动不会自动进入待审。

## 5. 变更文件

- `engine/modules/agent/llm/llm_agent.cpp`
- `engine/modules/agent/ui/agent_dock.cpp`
- `tests/fixtures/g126-project/addons/g126_probe/plugin.gd`
- `tests/g126_plan_repair.py`
- 本文件、`docs/206`、`docs/INDEX.md`
