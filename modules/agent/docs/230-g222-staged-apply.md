# G222：真正的 staged apply

> 状态：已实现并验收；`workspace.apply_patch` 的 LLM 文本补丁现在先进入会话 overlay，用户点“应用 N 个文件”之前项目文件完全不变，撤销只丢弃暂存。
>
> 范围只覆盖 `workspace.apply_patch` 的文本补丁。`workspace.batch` 的 UTF-8 文本 `write` 已由 G227 接入同一套 overlay，文本文件的 `copy/move/delete` 已由 G229 接入，`project.create` 的三份文本文件与文本 `resource.save` 已由 G230 接入；`mkdir`、二进制/压缩资源、`scene.save` 等仍直接写盘，不能把本里程碑表述为“所有写工具都已 staging”。

## 1. 问题

G221 把审阅页底部改成：

```text
全部撤销   对差异提问   应用 N 个文件
```

但底层语义仍是“工具调用即落盘、应用只是确认保留”。用户会看到“应用”按钮，却不知道文件其实已经改过；撤销也只是把文件写回，而不是丢弃一个尚未应用的提案。

G222 要建立的语义是：

1. LLM 发起的文本 patch 是**提案**，先进入会话暂存区。
2. agent 自己读文件、审阅页看 diff 时必须看到暂存内容。
3. 用户点“应用”才批量写项目文件，并建立编辑器 Undo。
4. 用户点“撤销”只丢弃暂存，不碰磁盘。

## 2. 实现

### 2.1 会话级 overlay

`AgentHost` 新增：

```cpp
struct StagedFile {
    String logical;
    String absolute;
    String before_text;
    bool before_exists = false;
    bool before_bom = false;
    String after_text;
    bool after_exists = false;
    bool bom = false;
};
HashMap<String, StagedFile> staged_files;
```

key 是 `<session_id>|<canonical logical>`，因此：

- 不同会话同一路径的暂存互不覆盖；
- 同一路径再次 patch 时保留最初的 before-image，只更新 after；
- 会话销毁时 `_destroy_session()` 调用 `discard_staged_files()`，不会泄漏到别的会话。

公开 API：

```cpp
bool stage_text_file(...);
bool get_staged_text(..., bool *r_bom = nullptr) const;
bool has_staged_file(...) const;
Array list_staged_files(...) const;
Dictionary apply_staged_files(const String &p_session_id);
Dictionary discard_staged_files(const String &p_session_id, const String &p_path = String());
```

### 2.2 工具执行入口

`ToolContext` 新增：

```cpp
bool stage_writes = false;
```

`call_tool_ex()` 从 options 读取 `stage_writes`；`LlmAgent::_call_tool()` 固定传 `true`，手动补丁的“接受并写盘”仍走 `call_tool(..., stage_writes=false)` 的原有路径。

`workspace.apply_patch` 在规划阶段优先读 overlay：

- `pf.exists` / `pf.current` / `pf.current_sha` / `pf.bom` 来自 `get_staged_text()`；
- 同一路径已有暂存时，重验阶段跳过磁盘基线比较；
- 真正写盘前若 `p_ctx.stage_writes && !dry_run`，调用 `stage_text_file()`，返回 `applied=false`、`staged=true`，**不创建 temp 文件、不 rename 项目文件**。

`workspace.read` 的 `mode=file` 优先返回 overlay；暂存删除返回 `not_found` 并说明“staged for deletion and has not been applied”。`mode=bytes` 和 `mode=tree` 仍读磁盘。

### 2.3 审阅与应用

- `LlmAgent::_read_text_for_diff()` / `_file_exists_for_diff()` 从文件级 static 改为成员函数，先查当前 `session_id` 的 overlay；审阅 diff 因此能看到尚未落盘的 after。
- `_capture_written_state()` 对 staged 路径只记录 `resource_after`，**不提前创建编辑器 Undo**。
- `LlmAgent::keep_writes()`：
  1. 收集当前 session 的 staged 路径；
  2. 调 `AgentHost::apply_staged_files()`；
  3. 任一文件基线冲突则整批不写，返回 `ok=false` / `code=conflict` / `conflicts`；
  4. 全部写入成功后，为每个 pending 文件创建一个“智能体写入：暂存改动”编辑器 Undo 事务；
  5. 标记 `resource_applied` 并清空待审基线。
- `LlmAgent::revert_writes()`：
  - staged 路径直接 `discard_staged_files()`，不读磁盘、不比较 after；
  - 已落盘的其他写工具仍走原有“比较 after 再写回 before”的逻辑。
- `AgentHost::apply_staged_files()`：
  - 先整批重验所有磁盘文件是否仍等于 before（含 BOM）；
  - 全部匹配才逐个写入/删除；
  - 任一写入失败按已写列表回滚；
  - 成功后清空该 session 的暂存记录，并记录 git change。

### 2.4 UI 文案

- 审阅横幅：`N 个文件 · +X −Y · 改动暂存中`。
- 审阅说明：`改动已暂存；应用后才会写入项目文件，撤销只丢弃暂存。`
- 对话待审条：`改动已暂存；应用后才会写入项目文件。`
- 审批卡：`批准后先进入暂存；应用时才写入项目文件。`
- `_apply_review_changes()` 处理 `llm_keep_writes()` 失败：显示 `应用失败，文件未写入：<path>：<reason>`，不隐藏待审条，不标记已确认。

## 3. 验证

构建：

```text
scons platform=windows target=editor accesskit=no d3d12=no \
  module_agenthost_enabled=no module_agent_enabled=yes -j6
EXIT=0
```

自动化：

- G200 `review_diff`：
  - `review_staged_disk_unchanged`：patch 完成后、应用前，`res://main.gd` 与原始内容完全一致；
  - `review_staged_disk_has_no_patch`：磁盘不含 `G200 review diff line`；
  - `review_read_sees_staged`：`workspace.read` 返回 overlay 中的新增行；
  - `review_apply_writes_disk`：点“应用 1 个文件”后磁盘才出现新增行；
  - G221 的 `review_ask_*` / `review_apply_*` 仍 PASS。
- G200 `--g207-revert`：
  - create 文件只暂存，磁盘不存在；撤销后仍不存在；
  - 用户在暂存路径创建自己的文件后撤销，overlay 被丢弃、用户文件保留；
  - `reverted=1`、`skipped=0`。
- G126 `repair` / `budget`：PASS；repair 在 done 后调用 `llm_keep_writes()`，再检查 `res://g126-repair.txt` 内容。
- G72：`approve_apply_ok` 后文件才存在，编辑器 Undo 仍以“智能体写入”开头，undo/redo 均通过。
- G166：headless 105 项、headful 111 项。
- G73、G75、G6：PASS。
- `tools/check.py`：`123 tools, 12 capabilities, 173 Python files`，`checks: OK`。

截图：

- `docs/evidence/g222/review-staged.png`：审阅页显示 `改动暂存中 / 改动已暂存 / 应用 1 个文件`，项目文件尚未写入。
- `docs/evidence/g222/chat-staged.png`：对话页待审条与工具卡。
- G166 五屏截图：`chat.png`、`review.png`、`workbench.png`、`workbench-team.png`、`history.png`、`preference.png`。

![G222 审阅页暂存态](evidence/g222/review-staged.png)

## 4. 边界

1. 只覆盖 `workspace.apply_patch` 的文本补丁；G227 已把 `workspace.batch` 的 UTF-8 文本 `write` 接入 overlay，G229 已把文本文件的 `copy/move/delete` 接入 overlay，G230 已把 `project.create` 的三份文本文件与文本 `resource.save` 接入 overlay。`mkdir`、二进制/压缩资源、`scene.save` 等仍直接写盘。
2. `workspace.read mode=tree` 不读 overlay；`script.run`、场景运行、测试等执行类工具仍看磁盘旧内容。G223 已把 `workspace.read mode=file/bytes` 与 `workspace.search` 接到 overlay，但这仍不是完整虚拟文件系统。
3. `apply_staged_files()` 的 before/after 只保存 UTF-8 文本与 BOM 标志；二进制文件的暂存不在本里程碑范围。
4. 应用时若用户在暂存期间修改了同一文件，整批返回 conflict，不会部分写入；这是有意的安全取舍。

## 5. 变更文件

- `engine/modules/agent/agent_host.h` / `agent_host.cpp`
- `engine/modules/agent/core/tool.h`
- `engine/modules/agent/workspace/patch_tool.cpp`
- `engine/modules/agent/workspace/workspace_read.h` / `workspace_read.cpp`
- `engine/modules/agent/llm/llm_agent.h` / `llm_agent.cpp`
- `engine/modules/agent/ui/agent_dock.cpp`
- `specs/tools/workspace.toml`
- `tests/fixtures/g126-project/addons/g126_probe/plugin.gd`
- `tests/fixtures/g72-project/addons/g72_probe/plugin.gd`
- `tests/g126_plan_repair.py`
- `docs/evidence/g222/*.png`
- 本文件、`docs/206`、`docs/228`、`docs/229`、`docs/INDEX.md`
