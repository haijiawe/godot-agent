# G230 — project.create 与文本 resource.save 进入 staged overlay

> 状态：G230 已实现并验收。主对话调用 `project.create` 或对 `.tres/.tscn` 执行非压缩 `resource.save` 时，文件先进入会话 overlay；应用前项目目录/目标文件不变，应用时才写盘。G231 已把当前编辑场景的 `.tscn` 保存也接入 overlay；G230 当时 `scene.save` 的直接保存是历史边界。
>
> 测试：G126 batch（含 G230 场景）PASS；G200 / G72 / G76 167 / G95 15 / `tools/check.py` PASS。构建 `EXIT=0`。

## 1. 问题

G229 之后，主对话的 `workspace.apply_patch`、`workspace.batch` 文本写入与文本 `copy/move/delete` 都已进入 overlay，但还有两类文本文件会绕过审阅：

- `project.create` 直接创建目录并写 `project.godot`、主场景、`main.gd`，审阅页没有 diff；
- `resource.save` 直接 `ResourceSaver::save` 到目标路径，审阅页只能把它标成“已写入”；
- `scene.save` 依赖编辑器的 pre-save、编辑器状态和外部资源保存，不能简单序列化为文本 overlay。

G230 处理前两项。`scene.save` 维持直接写盘，审批卡继续显示“批准后执行”。

## 2. `project.create`

`tool_project_create` 在 `p_ctx.stage_writes && !dry_run` 时：

1. 构造三份文本：`project.godot`、`main_scene`、`main.gd`；
2. 逐个调用 `AgentHost::stage_text_file()`，`before_exists=false`、`before_text` 为空、`after_exists=true`；
3. 返回 `staged=true`、`created=false`、`written=false` 和 `staged_files`（每项带 `path`、`before_exists`、`before_text`）；
4. 任一步失败时丢弃本批次已暂存的路径，不留下半套 overlay；
5. 应用走现有 `apply_staged_files()`，由 `_stage_write_disk()` 递归创建项目目录。

直接工具调用（`stage_writes=false`）和 dry-run 仍走原路径。

## 3. `resource.save`

`tool_resource_save` 只在以下条件进入暂存：

- `p_ctx.stage_writes=true`；
- `compress=false`；
- 目标扩展名是 `.tres` 或 `.tscn`；
- 现有目标可读为 UTF-8 文本（新建目标视为可读）。

实现：

1. 用 `ResourceSaver::save(resource, temp, 0)` 把资源序列化到 `user://agent_resource_stage_*.tres`，不带 `FLAG_CHANGE_PATH`，不改资源的 `get_path()`；
2. `read_text_file()` 读回临时文件；读取失败或现有目标为二进制时删除临时文件并回退原直接保存；
3. 成功时 `stage_text_file()` 写入 overlay，并调用 `AgentHost::stage_resource_save()` 记录 `handle + logical path`；
4. 返回 `staged=true`、`applied=false`、`written=false`，不 bump revision；
5. `apply_staged_files()` 写完文件后，重新 `resolve()` 句柄；句柄仍有效才 `assign_path()` + `bump_revision()`，已释放/过期的句柄直接丢弃，不复活；
6. `discard_staged_files()` / 会话销毁同时清掉待提交的句柄状态。

二进制 `.res`、`compress=true`、现有目标不可读为文本、临时序列化失败时仍直接写盘；审批卡对 `resource.save` 显示“文本资源暂存”，并明确二进制/压缩直接写入。

## 4. 审阅账本

工具结果新增：

```json
"staged_files": [
  {"path": "res://...", "before_exists": false, "before_text": "", "after_exists": true}
]
```

`LlmAgent` 新增 `_capture_staged_result()`：

- 在工具成功返回后，把 `staged_files` 的 before 状态补进 `resource_baselines`（已存在的不覆盖）；
- `_capture_written_state()` 同时扫描 args 和 result 的路径，读 overlay 作为 after；
- `llm_resources()` 从工具结果消息里能扫描到这些路径，审阅页因此有真实 diff 和 `staged=true`；
- `project.godot` 加入文本 diff 扩展名列表。

## 5. 审批文案

- `project.create`：`· 新项目暂存` / “新项目文件先进入暂存；应用时才创建目录并写入。”
- `resource.save`：`· 文本资源暂存` / “文本资源先进入暂存；二进制资源与压缩保存直接写入项目文件。”
- `scene.save`：G230 时仍是 `· 批准后执行` / “批准后执行；该工具会直接写入项目文件。”；G231 已改为按当前 `.tscn` 是否有暂存条件说明。

## 6. 验证

G126 batch 在原有 5 个 batch 调用和批量应用之后，追加：

- 第 6 个 LLM 工具调用 `project.create` 到 `res://g230_llm_project`，断言审阅条目存在、`staged=true`、`diff_available=true`，磁盘目录不存在；应用后 `project.godot` 存在；
- 同一会话再直接调用 `project.create` 到 `res://g230_created_project`，断言 `staged=true`、`created=false`、目录和文件都不存在；
- `resource.mutate` 创建 `StandardMaterial3D`，`resource.save` 到 `res://g230_staged_resource.tres`，断言 `staged=true`、`applied=false`、磁盘不存在；
- `llm_keep_writes()` 后断言嵌套项目的 `project.godot`、`main.tscn` 和 `g230_staged_resource.tres` 都存在。

新增 marker：`staged_project_result`、`staged_project_not_created`、`staged_project_disk_absent`、`staged_project_scene_disk_absent`、`staged_resource_handle`、`staged_resource_result`、`staged_resource_not_applied`、`staged_resource_disk_absent`、`staged_apply_ok`、`staged_project_applied`、`staged_project_scene_applied`、`staged_resource_applied`，以及 LLM 路径的 `batch_project_review_staged`、`batch_project_disk_absent`、`batch_project_applied`。

## 7. 边界

1. G230 时 `scene.save` 直接写盘；G231 已把当前 `.tscn` 保存接入 overlay：用 `PackedScene::pack` + `ResourceSaver` 的安全子集生成快照，应用时才写盘并同步编辑器保存状态。另存为、`.scn`、`with_preview` 和存在外部已编辑资源时仍走编辑器直接保存。
2. `project.create` 暂存的是新项目目录内的三份文本；应用后不会自动打开或注册新项目，仍需 `engine.relaunch(project_path=...)`。
3. `resource.save` 暂存只支持非压缩 `.tres/.tscn`；`.res`、`compress=true`、现有目标为二进制时直接写盘，审阅页会按 `staged=false` 显示“已写入”。
4. 资源句柄的 path/revision 延迟到应用才提交；应用前 `resource.query` 仍看不到新路径，这是 staged 语义，不是保存完成。
5. 团队/子代理和合成会话 `stage_writes=false`，仍由团队审批门控制，批准后直接落盘。
6. `apply_staged_files()` 仍先校验所有 before 状态；任一文件在暂存后被外部改动，整批不写并保留 overlay。
