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
- 其余写盘点（`scene/scene_save.cpp` 走 `stage_scene_save`、`resource_ref_tools.cpp`、`script_refactor.cpp`、`font_tools.cpp`、`engine_tools.cpp`）没有逐个挂 `note_written_file`：它们要么经 `workspace_util` 的共享函数落盘（已被覆盖），要么写的是不需要时间戳对齐的文件（脚本、字体、`.import` 侧车）。若后续出现别的文件类型复现同款弹窗，按同一处挂一次即可。
- 附带修掉 `tools/check.py` 的 layout 检查欠账：`tests/run_all.py` 与 `tests/timings.json` 是共享支撑文件、不带里程碑号，已进白名单；`docs/INDEX.md` 补齐 306/307/308 三条。