# 308 G275 编辑器写盘同步：修「文件已在 Godot 外部被修改」弹窗

> 现象：让 agent 改代码时，编辑器反复弹「文件已在 Godot 外部被修改／磁盘上的下列文件较新：`project.godot`」，必须手点「从磁盘重新加载」。用户质问「不会热更新的么」。本篇记录成因、修法、以及与旧行为的 A/B 证据。

## 1. 弹窗的判据

| 位置 | 作用 |
|---|---|
| `editor/editor_node.cpp:1174` | `NOTIFICATION_APPLICATION_FOCUS_IN`（切回编辑器、点窗口）触发扫描 |
| `editor/editor_node.cpp:1668` | `EditorNode::_scan_external_changes()` 逐项比时间戳 |
| `editor/editor_node.cpp:1699` | `project.godot` 判据：`FileAccess::get_modified_time(...) > ProjectSettings::get_last_saved_time()` |
| `editor/editor_node.cpp` `_scan_external_changes` 场景分支 | 打开的场景比 `EditorData::get_scene_modified_time(i)` |
| `editor/editor_node.cpp:9681` 起 | `disk_changed` 对话框（`忽略外部修改` / `从磁盘重新加载` / `取消`） |

所以这不是「热更新坏了」，而是**两个时间戳不一致**：磁盘 mtime 被写新了，编辑器记的 `last_save_time` 还是旧的。

`ProjectSettings::save()`（`core/config/project_settings.cpp:1085`）写盘后会重打 `last_save_time`，`load_custom()` 的文本加载路径（`:991`）也会重打。于是：

- 走 `project.setting`、`project.plugin` 这类**经 `save()`** 的写入：不弹窗。
- 走 `workspace.write` / `workspace.apply_patch` / `changes.keep` / `scene.save` 这类**直接写盘**的工具：mtime 超前而时间戳不动，下次切回编辑器就弹窗。

## 2. 修法（两层）

### 2.1 进程内写入：写盘后即时同步编辑器

新增 `modules/agent/workspace/editor_file_sync.{h,cpp}`：

```cpp
void agent::note_written_file(const String &p_absolute);
```

- 路径规范化后等于 `res://project.godot`：调用 `ProjectSettings::load_custom(path)`，一次完成「内存键值同步 + 重打 `last_save_time`」。
- 否则遍历 `EditorData::get_edited_scene_count()`，命中 `globalize_path(get_scene_path(i))` 的，把该场景的 `set_scene_modified_time(i, mtime)` 对齐。
- 非编辑器构建（游戏运行时）与 `EditorNode`/`ProjectSettings` 为空时直接返回；`#ifdef TOOLS_ENABLED` 隔离。
- `AGENT_DISABLE_EDITOR_FILE_SYNC` 环境变量可关掉，仅用于探针的反向对照。

挂钩的写入点（都在写盘成功之后）：

| 文件 | 位置 |
|---|---|
| `workspace/workspace_util.cpp` | `write_file_bytes`；`replace_file_atomic` 的三条成功分支（`ReplaceFileW` / `MoveFileW` / POSIX `rename`） |
| `workspace/workspace_write.cpp` | `_write_text_disk`（顺带补了 `file.unref()`） |
| `project/project_tools.cpp` | `write_text_file`（`project.autoload` 等改 `project.godot` 的文本写入路径） |

### 2.2 进程外写入：`project.godot` 静默重载，不再弹窗

`_scan_external_changes()` 里，如果**只有** `project.godot` 变新、没有打开的场景变新，直接 `_reload_project_settings()`（即 `ProjectSettings::setup(...)` 重读文件，同时重打时间戳）后返回，不弹对话框。

保留弹窗的只有「打开的场景被别人改了」——那条路径点「重新加载」会丢掉编辑器里的编辑，必须问人。`project.godot` 在编辑器里没有可丢的未保存副本（设置面板每个改动即刻落盘），所以静默重载是安全的，也是「热更新」该有的行为。

## 3. 证据

### 3.1 进程内路径：`tests/g275_file_sync.py`（13 项，0 失败）

流程走真实产品路径：`workspace.write`（`overwrite=true`）→ 需要时 `changes.keep` → 读回磁盘 → 断言 `ProjectSettings.get_setting("g275/probe_value")` 已经是新值；连做两轮（`first` / `second`），证明不是「首次加载恰好刷新」的一次性效果。

**反向对照**：设 `AGENT_DISABLE_EDITOR_FILE_SYNC=1` 重跑，结果 `memory_in_sync_first/second` 双红（`actual=<unset>`）而 `disk_has_value_*` 仍绿——磁盘写了、内存没同步，正是修复前的状态。探针不是假绿。

### 3.2 进程外路径：真编辑器 GUI 的 A/B

用一个最小项目起真编辑器（非 headless），从外部追加 `[g275] probe_value="gui"` 到 `project.godot`，再 `PostMessage(WM_ACTIVATEAPP, 0)` → `WM_ACTIVATEAPP, 1)` 造一次真正的「切出再切回」应用焦点（`platform/windows/display_server_windows.cpp:5860` 会把它翻成 `NOTIFICATION_APPLICATION_FOCUS_IN`），然后枚举该进程的所有可见窗口标题：

| 版本 | 焦点回归后的窗口标题 |
|---|---|
| 旧行为（静默分支临时关掉） | `文件已在 Godot 外部被修改` + `GUI Sync Check - Godot Engine` |
| 修复后 | `GUI Sync Check - Godot Engine` |

复现出的就是用户截图里那个弹窗标题，说明检测手段有效；修复后同一操作没有任何对话框。

## 4. 边界与遗留

- 本次只覆盖 `project.godot` 与**已打开场景**的时间戳同步。**未打开**的 `.tscn` / 资源被外部改动仍由文件系统扫描处理（那是正常的「重新导入」，不是这个弹窗）。
- 其余写盘点（`scene/scene_save.cpp` 走 `stage_scene_save`、`resource_ref_tools.cpp`、`script_refactor.cpp`、`font_tools.cpp`、`engine_tools.cpp`）没有逐个挂 `note_written_file`：它们要么经 `workspace_util` 的共享函数落盘（已被覆盖），要么不涉及脚本编辑器打开的文件。若后续出现别的文件类型复现同款弹窗，按同一处挂一次即可。

### 4.1 脚本编辑器的补充修法

脚本文件被 ScriptEditor 打开且带未保存修改时，直接写盘仍会触发「Files have been modified outside Godot」。现在 agent 的读写统一走 ScriptEditor 缓冲区：

- `workspace.read` / `patch_tools` 读取打开脚本时返回编辑器里的实时文本（包含未保存修改），结果带 `from_editor` / `unsaved`。
- `DocumentEditorContainer` / `ScriptEditor` 新增 `ensure_open_text_resource` / `ensure_open_script_text`：脚本未打开时先由编辑器加载并打开目标标签页，切到 Script 主界面但不抢焦点；已打开时把目标标签页切到前台。`workspace.write`、`changes.keep`（`apply_staged_files`）以及直接 `apply_patch` 写 `.gd` / `.cs` 时都会先确保脚本编辑器标签页存在，再走 CodeEdit 缓冲区并调用脚本编辑器自己的保存路径，因此 Agent 写代码时用户能在脚本编辑器里直接看到，且不会触发外部修改弹窗。新建脚本在磁盘写成功后刷新文件系统再打开标签页。
- 其他工具直接落盘脚本后，`note_written_file` 会调用 `ScriptEditor::sync_open_text_resource_from_disk()` 静默同步干净的标签页；脏标签页不会被覆盖。
- `g6_workbench.py` 覆盖两轮脚本真实流程：dirty script（编辑器里插入未保存内容 → `workspace_read` → `workspace_write` → `changes_keep` → 校验磁盘与缓冲区同时保留两边修改）与 closed script（未打开的 `g6_auto.gd` → `workspace_write` → `changes_keep` → 校验自动打开标签页、CodeEdit 在界面可见且含新内容、磁盘一致）。两轮在模拟应用焦点回归后都确认没有外部修改弹窗。headless / headful 均通过。
- 聊天场景下的脚本写入不再进入 review overlay：`workspace.write` 和全部命中 `.gd` / `.cs` 的 `apply_patch` 在审批通过后直接写进 ScriptEditor 缓冲区并落盘，不再需要额外的 `changes.keep` 步骤，改完立刻在脚本页可见。显式带 `stage_writes=true` 的底层 RPC 调用（如 `g292_changes_tools.py`）仍保留暂存语义。
- 写入后高亮改动：`replace_open_text_resource_text` 对比写入前后文本，自动滚到首个改动行并短暂选中改动范围（1.5 秒后自动取消选区，避免误覆盖）；新建脚本打开后短暂高亮整篇。
- `script.rename_symbol` / `script.format` 以及 `workspace.batch` 的脚本 `write` / `copy` / `move` 也改走同一脚本编辑器通道：读打开脚本时取编辑器缓冲；写/格式化/重命名走脚本编辑器保存；批量移动前要求脚本已保存，移动后自动切到新路径标签页；删除操作仍保留暂存审阅。
- 混合补丁拆分：聊天里的 `workspace.apply_patch` 同时包含 `.gd`/`.cs` 和非脚本文件时，脚本部分直接写进脚本编辑器并落盘，非脚本部分仍进入暂存审阅，结果里分别返回 `direct_files` / `staged_files`。
- 审批沿用现有聊天审批卡：首次允许后点 `Always Allow` 可把该工具加入本会话 allow 偏好，后续同类调用不再弹审批。
- 逐段直播写入暂未实现：当前工具调用是同步契约，且 Godot 主线程在工具返回前不会重绘；要实现真正的逐字/逐段出现，需要把脚本写入改成异步工具协议并在流式参数阶段分片提交，风险高于当前收益。
- 附带修掉 `tools/check.py` 的 layout 检查欠账：`tests/run_all.py` 与 `tests/timings.json` 是共享支撑文件、不带里程碑号，已进白名单；`docs/INDEX.md` 补齐 306/307/308 三条。