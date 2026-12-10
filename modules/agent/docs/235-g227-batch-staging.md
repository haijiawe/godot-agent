# G227：`workspace.batch` 的文本写入进入 staged overlay

> 状态：已实现并验收。主对话通过 `workspace.batch` 写 UTF-8 文本时，先进入会话暂存；应用前项目文件不变。复制、移动、删除、建目录仍直接执行。

## 1. 问题

G222–G226 之后，`workspace.apply_patch` 和读取面已经统一到会话 overlay，但 `workspace.batch` 仍把 `write` 直接写盘：

- LLM 用批量写入生成多个文本文件时，审阅页看不到这些改动；
- 点“应用”不会写这些文件，因为它们从未进入暂存账本；
- 审批卡对 `workspace.batch` 仍说“批准后执行；该工具会直接写入项目文件”，与文本写入的实际语义不符；
- `workspace.batch` 在资源面板里的 action 是 `use`，不会创建审阅 diff，也不会走 `keep_writes()` 的暂存应用。

## 2. 实现

### 2.1 batch 文本 write 暂存

`engine/modules/agent/workspace/workspace_batch.cpp`：

- 当 `p_ctx.stage_writes && !dry_run` 时，`action=write` 先尝试把 `data_base64` 解码为 UTF-8 文本。
- 目标文件不存在，或目标现有内容可读为 UTF-8 文本时：
  - 读取目标当前的 before 文本、是否存在、BOM；
  - 调用 `AgentHost::stage_text_file()` 写入当前会话 overlay；
  - 返回项带 `staged=true`、`written=false`，不创建 temp、不 rename、不碰磁盘。
- 目标现有内容是二进制，或 payload 不是合法 UTF-8 时，回退到原来的直接写盘路径；二进制写入仍不在 staged 模型内。
- `apply_staged_files()` 已有 `_stage_write_disk()`，会在应用时递归创建父目录，因此暂存新建文件的 `create_dirs` 语义保留。

### 2.2 混合 batch 的顺序保护

G227 时 `workspace.batch` 的 `copy/move/delete/mkdir` 继续直接操作磁盘；G229 已把文本文件的 `copy/move/delete` 也接入 overlay，`mkdir` 与二进制操作仍直接执行。为避免“暂存写之后又用磁盘旧内容复制/删除”的静默错序：

- 执行非 `write` 操作前，检查 `from`/`to` 是否命中：
  - 当前会话已有的 staged 文件；
  - 本批次更早的 staged write 目标。
- 命中时返回 `staged_conflict`，提示先应用或丢弃暂存，或拆成多批。
- 该保护只拦截会与暂存路径重叠的结构操作；不相关的复制/删除/建目录仍可与文本写入同批执行。

### 2.3 资源面板与审阅

`engine/modules/agent/llm/llm_agent.cpp`：

- `_resource_action("workspace.batch")` 明确返回 `"write"`。batch 的工具名不含 write/save/apply 等动词，原逻辑会落到 `"use"`，导致：
  - 不捕获 before 基线；
  - 不生成 after / diff；
  - `keep_writes()` 只清账本、不应用暂存。
- 现在 batch 的 `to` 文本路径会进入 `resource_baselines` / `resource_after`，审阅页能看到 diff；`keep_writes()` 会先应用该会话的 staged 文件，再建立编辑器 Undo。由于暂存账本可能同时包含 `workspace.apply_patch` 与 `workspace.batch` 的改动，Undo 动作名使用统一的“智能体写入：暂存改动”，不再硬编码某个工具名。

### 2.4 主对话与团队子代理的边界

同一文件里把 `_call_tool()` 的 `stage_writes` 从固定 `true` 改为 `!ephemeral`：

- 用户主对话：`stage_writes=true`，文本写入先暂存，走审阅。
- 团队/子代理：`ephemeral=true`，写入仍由父代理的团队审批门控制，批准后直接落盘。合成会话没有审阅页面，若也暂存，会出现“团队已批准但文件永远不落盘”的死角。
- G159 的团队受控写入因此保持原语义：91 项断言仍全 PASS。

### 2.5 审批文案与工具契约

`engine/modules/agent/ui/agent_dock.cpp`：

- `workspace.apply_patch`：`· 批准后暂存` / `批准后先进入暂存；应用时才写入项目文件。`
- `workspace.batch`：`· 文本改动暂存` / `文本写入、复制、移动、删除先进入暂存；二进制与建目录直接执行。`（G229 后的文案）
- 其他写工具：`· 批准后执行` / `批准后执行；该工具会直接写入项目文件。`

`specs/tools/workspace.toml` 同步更新 `workspace.read`、`workspace.batch`、`workspace.search`、`workspace.diagnostics` 的 summary，并重新生成 `register_tools.cpp`。

## 3. 验证

构建：

```text
scons platform=windows target=editor accesskit=no d3d12=no \
  module_agenthost_enabled=no module_agent_enabled=yes -j6
EXIT=0
```

G200 `review_diff` 新增：

- `review_batch_staged`：`workspace.batch` 写 `res://g227_batch.txt` 返回 `staged=true`、`written=false`；
- `review_batch_disk_absent`：应用前磁盘没有该文件；
- `review_batch_reads_staged`：`workspace.read` 从 overlay 读到 `G227 batch staged`；
- `review_batch_staged_conflict`：同一批/后续 batch 的 `delete` 命中暂存路径时返回 `staged_conflict`，不会删除磁盘旧文件。

G126 新增 `batch` 场景，走真实 `LlmAgent` 回路：

- mock 返回 `workspace_batch` 文本写入；
- done 后磁盘仍无文件，`llm_resources()` 有 `workspace.batch` 的 `write` 条目和 diff；
- `llm_keep_writes()` 应用后文件存在且内容为 `G227 LLM batch`；
- 断言：`batch_staged_disk_absent`、`batch_review_entry`、`batch_review_action`、`batch_review_diff`、`batch_apply_file_exists`、`batch_apply_content`。
- G229 已把该场景扩展为 5 个连续 batch 调用，覆盖文本 write/copy/move/delete 与二进制 copy；G227 的断言仍保留。

回归结果：

- G126 repair / budget / batch：PASS；
- G159 团队受控写入：91 项，PASS；
- G200：`G200_FAILURES=0`、`G200_RESULT=PASS`；
- G72：PASS；
- G166：105 项，PASS；
- `tools/check.py`：`123 tools, 12 capabilities, 173 Python files`，`checks: OK`。

补完审批文案里的“二进制/非 UTF-8 直接写入”说明，并把 staged 应用的 Undo 动作名从硬编码 `workspace.apply_patch` 改为“智能体写入：暂存改动”后，再次构建 `EXIT=0`，重跑 G200、G126 batch / repair、G72 均 PASS，确认 Undo 仍以“智能体写入”开头。

## 4. 边界

1. G227 时 `workspace.batch` 的 `copy/move/delete/mkdir` 仍直接执行，不读 overlay；G229 已把文本 `copy/move/delete` 接入，`mkdir` 和二进制操作仍直接执行。与暂存路径重叠时由 `staged_conflict` 拦截，不相关的混合批仍按顺序执行。
2. 只暂存可解码为 UTF-8 的文本 `write`；二进制 payload、现有二进制目标的覆盖仍直接写盘，审批文案已说明“文本写入暂存”。
3. 团队子代理和合成会话不进入 staged overlay；它们的写入由团队审批门控制，批准后直接落盘。
4. `scene.save` 仍直接写盘；G230 已把 `project.create` 与文本 `resource.save` 接入 overlay，二进制/压缩资源仍直接写盘。
5. `script.run`、场景运行、测试、`runtime.*` 继续执行磁盘上已应用的文件；未应用的暂存代码不应被执行。
6. 批次不是原子事务：失败会停在第一个错误，之前已执行的结构操作和已写入的暂存项会保留。

## 5. 变更文件

- `engine/modules/agent/workspace/workspace_batch.cpp`
- `engine/modules/agent/llm/llm_agent.cpp`
- `engine/modules/agent/ui/agent_dock.cpp`
- `specs/tools/workspace.toml`
- `engine/modules/agent/register_tools.cpp`（生成）
- `tests/fixtures/g126-project/addons/g126_probe/plugin.gd`
- `tests/g126_plan_repair.py`
- 本文件、`docs/206`、`docs/228`–`234`、`docs/INDEX.md`
