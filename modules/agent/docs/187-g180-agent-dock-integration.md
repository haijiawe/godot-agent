# G180 Agent 右栏一体化与更多拖入数据

## 背景

G179 已经能把场景节点、文件、资源、检查器属性和通用字典拖进 `AgentDock` 的输入框，但 Agent 仍保留“侧窗”按钮、浮动 `Window`、自动浮起和底部团队/审批/任务 sidecar。用户明确要求：

> 让 agent 固定在右侧，别让他独立出来，直接搞到一个整体。
>
> 还有哪些可以拖动让 agent 看到的。

这一轮把 Agent 收回编辑器右栏，并扩大 Godot 编辑器内部可拖入的 payload。拖入仍然只填输入框，不自动发送，不改变聊天和工具协议。

## 固定右栏

`AgentDock` 现在只作为编辑器停靠面板存在：

- 默认 `DOCK_SLOT_RIGHT_UL`，最小尺寸 `560 × 300`（G232 从 520 提升，对齐设计稿）。
- `set_closable(false)`：不再提供关闭按钮，切页签或切场景都不会把 Agent 关掉。
- `set_available_layouts(DOCK_LAYOUT_VERTICAL | DOCK_LAYOUT_HORIZONTAL)`：去掉浮动和主屏布局。
- 删除 `WorkbenchFloat`（“侧窗”）按钮、`_open_workbench_window()`、`make_floating()` 路径、`_update_sidecar_layout()`、`_toggle_workbench_sidecar()`、`_apply_workbench_sidecar_state()`、`_schedule_auto_float()`、`_maybe_auto_float()` 和 `_render_sidecar()`。
- 删除 `WorkbenchSidecar` 整块 UI（团队/审批/任务折叠条）；这些信息已经在团队页、审批页和任务页里。
- 删除 `agent/workbench/auto_float` 读取。旧工程里残留这个键不会报错，也不会再触发自动浮起。
- `_notification()` 只保留 `RESIZED` 时贴合拖拽投放层、`DRAG_BEGIN` 显示、`DRAG_END` 隐藏。

Agent 现在和检查器、信号、分组在同一套右栏 tab 里，不再有独立窗口。

## 扩展拖入数据

在 G179 的节点、文件/目录、资源、检查器属性、通用字典之外，新增以下 Godot 编辑器 payload 的专门格式化：

| 来源 | payload | 填入输入框的语义 |
| --- | --- | --- |
| 检查器数组元素 | `{"type":"property_array_element","property_array_prefix":String,"index":int}` | `数组元素：前缀[index]` |
| 音频总线效果 | `{"type":"audio_bus_effect","bus":int,"effect":int}` | 总线名 + 第 N 个效果 + `AudioEffect` 类 |
| 音频总线重排 | `{"type":"move_audio_bus","index":int}` | 总线名 + 总线索引 |
| 动画轨道 | `{"type":"animation_track","group":String,"index":int}` | 轨道组 + 索引 |
| 3D 骨骼 | `{"type":"skeleton_bone","source":ObjectID}` | 骨骼树项文本 + `bones/N` 路径 |
| 脚本列表 | `{"type":"script_list_element","script_list_element":Node}` | 脚本文档名；没有文档名时退回节点脚本路径/类名 |
| 自动加载 | `{"type":"autoload","autoloads":PackedStringArray}` | 自动加载名 + 目标路径，最多 12 项 |
| 输入映射 | `{"input_type":"action"|"event","source":ObjectID}` | `动作 名称（N 个事件）` 或 `事件 名称（动作 名称）` |
| 本地化 | `{"type":"localization_editor_translation_item"|"localization_editor_pot_item","item":TreeItem}` | 翻译/翻译模板条目 + 第 N 项 |
| 导出预设 | `{"type":"export_preset","preset":int}` | 预设名 + 平台名；没有预设时显示序号 |
| 导出补丁 | `{"type":"export_patch","patch":int}` | 第 N 个补丁 |
| 远程调试场景树 | 带双引号的 `String` NodePath | `远程场景节点：Root/Player` |

`_can_drop_artifact()` 同步接受无 `type` 的输入映射字典、带 `item` 的本地化字典、带 `autoloads` 的字典，以及首尾都是双引号的普通字符串；普通文本选择不会被劫持。

新增的格式化 helper：

- `_artifact_tree_item_text()`：从 `ObjectID`/`Object` 解析 `TreeItem`，返回 `文本（metadata）`，用于骨骼、输入映射和本地化。
- `_artifact_script_text()`：优先 `ScriptEditorBase::get_document_name()`，其次节点脚本路径，最后类名。
- `_artifact_audio_bus_text()` / `_artifact_audio_effect_text()`：通过 `AudioServer` 取总线名和效果类。
- `_artifact_action_text()`：解析输入映射 `TreeItem` 的 `__action`/`__name`/`__event` 元数据。

输入框的提示同步改成“节点 / 文件 / 资源 / 参数”，投放层标题和底部提示也加上了“资源”。

## 实现位置

- `engine/modules/agent/ui/agent_dock.h`
  - 删除 float/sidecar/auto-float 成员和方法声明。
  - 新增 `_artifact_tree_item_text`、`_artifact_script_text`、`_artifact_audio_bus_text`、`_artifact_audio_effect_text`、`_artifact_action_text`。
- `engine/modules/agent/ui/agent_dock.cpp`
  - 删除浮动窗口、自动浮起、sidecar 布局和 sidecar 渲染。
  - `_artifact_context_text()` 增加上述专门分支；未识别的 payload 仍走通用键值摘要。
  - 新增 `editor/export/editor_export.h`、`editor/script/script_editor_base.h`、`scene/gui/tree.h`、`servers/audio/audio_server.h`。
- `tests/g166_workbench_layout.py`、`tests/fixtures/g166-workbench-layout/`
  - 断言“没有侧窗按钮、没有 sidecar、dock 与编辑器同一窗口、dock 在右半区”。
- `tests/g168_chat_context.py`、`tests/fixtures/g168-chat-context/`
  - 同样改为固定右栏断言，不再打开浮动窗口，不再生成 `workbench-team-context-float.png`。
- `tests/g179_artifact_drop.py`、`tests/fixtures/g179-artifact-drop/`
  - 覆盖数组元素、音频效果/总线、动画轨道、骨骼、输入动作、本地化、脚本、自动加载、导出预设/补丁、远程节点和通用数据。

## 验证

构建：

```powershell
cd D:\godot-master\godot-master
uvx --from scons --with zstandard scons platform=windows target=editor accesskit=no d3d12=no module_agenthost_enabled=no module_agent_enabled=yes -j6
```

结果：构建通过，`module_agent` 重新链接；`build-g180.log` 无 C4458 遮蔽警告。

真窗口与回归：

| 测试 | 结果 |
| --- | --- |
| `tests/g179_artifact_drop.py` | `G179_CHECKS=30`，`G179_FAILURES=0` |
| `tests/g166_workbench_layout.py` | `G166_CHECKS=38`，通过 |
| `tests/g168_chat_context.py --headful` | `G168_FAILURES=0`，`G168_RESULT=PASS`，17 项 |
| `tests/g171_provider_settings.py` | `G171_FAILURES=0`，87 项 |
| `tests/g173_chat_model_picker.py` | `G173_FAILURES=0`，39 项 |
| `tools/check.py` | 123 tools / 12 capabilities / 167 Python 文件，`checks: OK` |

G168 输出中的真实停靠链路：

```text
WorkbenchTabs(549×764) → Agent(549×876) → DockSlotRightUL(559×931)
```

说明 Agent 仍在编辑器右侧 `DockSlotRightUL`，且与编辑器主窗口同一个 `Window`。

G179 走真实 viewport 拖拽链路，必须在真窗口里跑；探针在每次拖拽前把系统光标 `Input.warp_mouse()` 到 Dock 中心，避免编辑器窗口被其他窗口遮挡时偶发收不到拖拽释放。

## 证据

- `docs/evidence/g180/agent-dock-right.png`：固定右栏后的编辑器真机截图。
- `docs/evidence/g179/artifact-drop-overlay.png`：拖拽中的投放层。
- `docs/evidence/g179/artifact-drop-filled.png`：松手后输入框收到上下文。
- `docs/evidence/g179/artifact-drop.log`：30 项拖入验收日志。

## 边界

- `set_available_layouts()` 只能区分垂直/水平/浮动/主屏，Godot 当前没有“只允许右侧”的 layout 位；因此手动把 Agent 页签拖到左侧 dock 仍可能成功。默认位置、持久化布局和所有 UI 入口都指向右栏，但没有拦截底层 tab 拖拽。若要做到绝对锁死，需要在 `EditorDockManager` 层拦截 `_move_dock`，这一轮没有改引擎 dock 管理器。
- `property_array_element` 只有前缀和索引，没有对象引用，无法还原完整属性路径。
- `animation_track` 只有轨道组和索引，没有 `Animation` 资源，无法读出轨道类型和关键帧。
- 输入映射的事件行依赖父级 `TreeItem` 的 `__name`；如果未来 Godot 改元数据键名，需要同步调整 `_artifact_action_text()`。
- 仍不支持从操作系统桌面直接拖文件进编辑器；桌面文件先放进 FileSystem，再从 `res://` 拖入。
