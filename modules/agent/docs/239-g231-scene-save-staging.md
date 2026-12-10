# G231 — scene.save 当前场景进入 staged overlay

> 状态：已实现并验收。主对话对当前编辑场景执行 `scene.save` 时，`.tscn` 快照先进入会话 overlay；应用前项目文件不变，应用时才写盘并同步编辑器“已保存”状态。
>
> 测试：构建 `EXIT=0`；G126 batch PASS（新增 G231 场景暂存/审阅/应用 marker）；G76 167/0、G95 15/0、G200 PASS、G72 PASS、G159 91 项、G166 105 项全通过。

## 1. 问题

G230 之后，文本补丁、`workspace.batch` 文本写入、`project.create` 和文本 `resource.save` 都已进入 overlay，但 `scene.save` 仍直接调用 `EditorInterface::save_scene()`。LLM 保存当前场景时，审阅页看不到 diff，磁盘在用户点“应用”前就被改写。

直接把 `PackedScene::pack()` 得到的文本塞进 overlay 也不够：编辑器 `_save_scene()` 还会执行 pre/post save 通知、`apply_changes_in_editors()`、动画 mixer 备份/恢复、`_save_external_resources()` 和编辑器保存状态更新。G231 只复制其中不产生项目文件副作用的安全子集。

## 2. 暂存条件

`tool_scene_save` 在以下条件同时满足时暂存：

- `p_ctx.stage_writes=true` 且非 dry-run；
- 保存当前场景（`path` 为空或等于 `current_path`），不是 `save_as`；
- 目标为 `.tscn` 文本场景；
- `with_preview=false`；
- 目标文件已存在且可读为文本；
- 当前没有其他标记为 edited 的 `res://` 缓存资源（`PackedScene` 除外）。

`save_as`、`.scn`、`with_preview`、目标不可读为文本，或存在外部 edited 资源时，仍走原来的 `EditorInterface::save_scene/save_scene_as` 直接保存。这样不会把编辑器会一并保存的外部资源误报成“只暂存了场景”。

## 3. 快照生成

暂存路径使用 `user://agent_scene_stage_<ticks>.tscn`。生成步骤对齐 `EditorNode::_save_scene()` 的安全子集：

1. `root->propagate_notification(NOTIFICATION_EDITOR_PRE_SAVE)`；
2. `EditorData::apply_changes_in_editors()`；
3. 递归 `AnimationMixer::make_backup()` + `clear_caches()`，pack 后 `restore()`；
4. `PackedScene::pack(root)`；
5. `root->propagate_notification(NOTIFICATION_EDITOR_POST_SAVE)`；
6. `ResourceSaver::save(snapshot, temp, FLAG_REPLACE_SUBRESOURCE_PATHS)`；
7. `read_text_file()` 读回文本，删除临时文件；
8. `AgentHost::stage_text_file()` 写入 overlay；
9. `AgentHost::stage_scene_save()` 记录 `scene_index`、`history_id`、`UndoRedo::get_version()`、`previous_path`。

不调用 `EditorNode::save_scene_to_path()`：它会改变编辑场景身份、触发 `scene_saved`、执行 `_save_external_resources()` 并提前写项目外部资源，不能作为“应用前项目文件不变”的实现。

## 4. 应用与编辑器状态

`apply_staged_files()` 在写任何文件前校验场景暂存：

- `EditorNode` 仍存在；
- `scene_index` 仍指向已打开场景；
- 根节点 `scene_file_path` 仍等于 `previous_path`；
- `EditorUndoRedoManager::get_history_undo_redo(history_id)->get_version()` 仍等于暂存时的版本。

任一不满足即整批冲突，返回 `ok=false`、`code=conflict`，不写任何文件，overlay 保留。场景在暂存后又被编辑时，不会把旧快照静默盖到新编辑上。

写盘成功后：

- `EditorData::set_scene_modified_time()`；
- `EditorData::set_scene_as_saved()`；
- `EditorFileSystem::update_file()`；
- `EditorSceneTabs::update_scene_tabs()`；
- `invalidate_scene_cache()`；
- 清除 `StagedSceneSave`。

因此应用后 tab 不再显示未保存，重新读取场景能拿到暂存内容。

## 5. 审阅与 UI

`scene.save` 的 staged 结果带 `staged=true`、`applied=false`、`saved=false`、`written=false` 和 `staged_files`；`LlmAgent::_capture_staged_result()` 把 before 文本补进 `resource_baselines`，审阅页显示 `staged=true`、`diff_available=true` 和真实 `.tscn` diff。

审批卡对 `scene.save` 使用：

- 元信息：`· 当前场景文本暂存`
- 说明：“当前 .tscn 先进入暂存；另存为、.scn、预览缩略图或存在外部已编辑资源时直接写入。”

条件不满足时实际走直接保存，因此文案不把直接写盘说成暂存。

## 6. 测试

G126 batch 在 G230 直接暂存测试之后追加 `g231-scene` mock 对话：

1. 打开 `res://main.tscn`，`scene.mutate` 创建 `G231StagedNode`；
2. mock 模型调用 `scene_save`，审批偏好为 allow；
3. 断言调用完成、磁盘 `main.tscn` 不含 `G231StagedNode`；
4. 断言 `llm_resources()` 有 `res://main.tscn` 条目，`staged=true`、`diff_available=true`，diff 含 `G231StagedNode`；
5. `llm_keep_writes()` 后断言磁盘含节点，且 `EditorInterface.get_unsaved_scenes()` 不含 `res://main.tscn`。

新增 marker：`scene_stage_root_open`、`scene_stage_current_path`、`scene_stage_disk_before`、`scene_stage_mutate`、`scene_stage_configured`、`scene_stage_ask`、`scene_stage_llm_done`、`scene_stage_disk_absent`、`scene_stage_review_entry`、`scene_stage_review_staged`、`scene_stage_review_diff`、`scene_stage_review_marker`、`scene_stage_apply_ok`、`scene_stage_applied`、`scene_stage_editor_clean`。

实测 `G231_APPLY={"applied":1,"files":[{"ok":true,"path":"res://main.tscn","staged":true}],"ok":true}`，G126 `FAILURES=0 / RESULT=PASS`。

## 7. 边界

1. 只覆盖当前场景的 `.tscn`。`save_as` 会改变编辑器场景身份，`.scn` 是二进制，`with_preview` 会生成缩略图；三者继续直接保存。
2. 存在外部 edited 缓存资源时继续直接保存，因为 `_save_external_resources()` 会保存这些资源，staged 快照无法代表它们。
3. 暂存快照由 `PackedScene::pack` 生成，应用后的 `.tscn` 可能新增/更新 `uid` 与 `unique_id`；这是编辑器 pack 的正常输出，场景可正常加载。
4. 场景暂存期间用户继续编辑，应用会返回 conflict，不会覆盖新编辑；当前没有自动把冲突场景重新快照的 UI 动作。
5. 团队/子代理和 `stage_writes=false` 的合成会话仍直接保存，由团队审批门控制。
6. `script.run`、场景运行、`runtime.*` 仍读取已应用磁盘文件，不读取 overlay。
