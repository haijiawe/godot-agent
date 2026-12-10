# G221：审阅页“应用 N 个文件”与“对差异提问”

> 状态：已实现并提交；审阅页不再只有“全部保留”，而是按文件数动态显示“应用 N 个文件”，并补上设计稿的“对差异提问”。
>
> 本里程碑补的是应用/提问的 UI 与确认账本。后续 [G222](230-g222-staged-apply.md) 已把 `workspace.apply_patch` 改为真正的会话 overlay：应用前不写项目文件，撤销只丢弃暂存；本文第 4 节保留当时的边界说明，作为演进记录。

## 1. 问题

G220 把审阅页改成单列后，底部只有：

```text
← 对话                 全部撤销   全部保留
```

设计稿要求：

```text
拒绝   对差异提问   应用 1 个文件
```

“全部保留”只是把待审条隐藏，审阅页里的文件仍然一直显示；也没有一个明确的“应用”结果。用户无法区分“先放着”和“已经确认应用”。

## 2. 实现

### 2.1 LlmAgent 的应用账本

新增：

```cpp
Dictionary LlmAgent::keep_writes();
HashMap<String, bool> resource_applied;
```

`keep_writes()`：

- 遍历当前 `resource_baselines`；
- 标记 `resource_applied[path] = true`；
- 清空该路径的待审基线；
- 保留 `resource_after`，让后续同一路径的写入仍能生成正确的编辑器 UndoRedo；
- 返回 `{ok, applied, files}`。

`resources()` 对已应用文件输出 `applied=true`；`_capture_write_baselines()` 在路径再次写入时 `resource_applied.erase(path)`，让新改动重新回到待审。

### 2.2 AgentHost API

新增绑定：

```cpp
Dictionary AgentHost::llm_keep_writes();
ClassDB::bind_method(D_METHOD("llm_keep_writes"), &AgentHost::llm_keep_writes);
```

### 2.3 审阅页

- `ReviewKeep` 从“全部保留”改为动态 `应用 N 个文件`；无待审文件时显示 `应用 0 个文件` 并禁用。
- 点击调用 `_apply_review_changes()`：
  - `host->llm_keep_writes()`；
  - `changes_acknowledged = true`，隐藏待审条；
  - 重置 `last_resources_signature` 并刷新审阅；
  - 状态条显示 `已应用 N 个文件；待审记录已清空。`
- 资源页仍保留这些文件，并追加 `· 已应用`，避免“应用后文件从资源页消失”。
- 审阅页空态改为 `本会话没有待审改动；已应用或已撤销的文件不再占用审阅。`

### 2.4 “对差异提问”

- 新增 `ReviewAsk`，与“全部撤销”“应用 N 个文件”并排；无待审文件时禁用。
- 点击后：取当前选中文件路径（没有选中就取第一个待审文件），切回对话页，把“请解释 <path> 的改动，并指出风险。”填入 `ChatInput` 并聚焦；不会自动发送，用户可继续补充。
- 这样设计稿底部的第三个动作不是装饰按钮，而是把审阅上下文带回对话。

## 3. 验证

- 构建：`scons ... EXIT=0`。
- G166 headless：`105` 项；headful：`111` 项；`g220_review_apply_state` 验证空态“应用 0 个文件”与禁用，`g221_review_ask_state` 验证“对差异提问”存在且空态禁用。
- G200 `review_diff`：
  - `review_ask_label`：按钮文案为“对差异提问”且有待审时可用；
  - `review_ask_prefills_prompt`：点击后 `ChatInput` 含 `main.gd`，并切回对话页；
  - `review_apply_label`：按钮显示“应用 1 个文件”；
  - `review_apply_clears_files`：应用后 `ReviewFiles` 清空；
  - `review_apply_resource_flag`：`llm_resources()` 中该文件 `applied=true`；
  - `review_apply_hides_bar`：待审条隐藏。
- G207 `--g207-revert` 仍 PASS，撤销与应用互不影响。
- G72、G73、G75、G6 全 PASS。

截图：`docs/evidence/g221/review-changed.png` 显示审阅页底部 `全部撤销 / 对差异提问 / 应用 1 个文件`。

![G221 审阅页应用与提问](evidence/g221/review-changed.png)

## 4. 边界（G221 当时）

G221 完成时，真正“写入先暂存、应用时才写项目文件”的 shadow staging 尚未引入；工具协议是写入即落盘，应用是确认保留并清空待审账本。该边界已由 G222 改变：`workspace.apply_patch` 的 LLM 文本补丁现在先进入会话 overlay，`workspace.read` 与审阅 diff 优先读 overlay，点“应用”才批量写盘并建立编辑器 Undo，撤销只丢弃 overlay。G227 又被 `workspace.batch` 的 UTF-8 文本 `write` 接入 overlay，G229 把文本文件的 `copy/move/delete` 也接入；G230 把 `project.create` 的三份文本文件与文本 `resource.save` 接入 overlay。`mkdir`、二进制/压缩资源、`scene.save` 等仍直接写盘，详见 [230-g222-staged-apply.md](230-g222-staged-apply.md)、[235-g227-batch-staging.md](235-g227-batch-staging.md)、[237-g229-batch-structural-staging.md](237-g229-batch-structural-staging.md) 与 [238-g230-project-resource-staging.md](238-g230-project-resource-staging.md)。
