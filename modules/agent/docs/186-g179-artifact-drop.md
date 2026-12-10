# G179 编辑器产物拖入智能体

> G180 已移除浮动侧窗和自动浮起，Agent 固定回右栏；“侧窗仍可用”等描述只记录 G179 当时状态，当前行为见 `187-g180-agent-dock-integration.md`。

## 背景

G175–G178 把右侧 `AgentDock` 做成了游戏开发工作台：有场景/选中节点/脚本上下文条，也有“场景诊断、修复脚本、生成玩法”等动作。但这些上下文要么靠刷新读取，要么靠按钮带入。用户要的是把编辑器里已经做好的东西直接拖给智能体：

> 比如你做好的节点，文件啥的或者是参数数据啥的拖动过去。不止这些还有其他东西也可以拖动，也就是数据，让 agent 变成游戏引擎的一体。

这一轮只做编辑器内部数据拖放，不把 Agent 做成独立网页，也不改变聊天发送协议。

## 支持的拖入数据

| 来源 | Godot payload | 填入输入框的内容 |
| --- | --- | --- |
| 场景树节点 | `{"type":"nodes","nodes":[NodePath...],"scene_root":Node}` | 场景路径、节点相对路径、类型、脚本；场景根会标“场景根” |
| 文件系统 | `{"type":"files"|"files_and_dirs","files":[...]}` | `res://`/`user://` 路径；文件附资源类型，目录标“目录” |
| 资源 | `{"type":"resource","resource":Resource}` | 资源路径或名称、资源类 |
| 检查器属性 | `{"type":"obj_property","object":Object,"property":StringName,"value":Variant}` | 对象引用、属性名、当前值、值类型 |
| 其他编辑器数据 | 带 `type` 的字典 | 最多 12 个键值；跳过 `type/from/scene_root/source_picker/editor` |
| 直接对象/数组 | `Object` / `Array` / `PackedStringArray` | 节点、资源、逐项数据或文件路径 |

编辑器 dock 布局拖拽（`tab`、`tab_container_tab`）被排除，不抢编辑器自己的面板重排。

## 交互

- 拖拽进入编辑器时，AgentDock 上出现全 Dock 投放层，只在拖拽期间显示，不影响平时的点击和文本拖放。
- 投放层显示箭头、标题“把节点 / 文件 / 参数交给智能体”、说明“松开后填入输入框，不会自动发送”，并用一行预览显示检测到的数据。
- 松手后切回“对话”页，把格式化上下文填入输入框，不自动发送；底部状态提示“已把拖入数据填入输入框；补充要求后按回车发送。”
- 输入框占位文案改为“描述要做的玩法，或把节点 / 文件 / 参数拖进来…”，底部提示改为“回车发送 · 可拖入节点 / 文件 / 参数”。

填入的上下文统一是 `（拖入数据：...）`，例如：

```text
（拖入数据：文件 res://project.godot）
（拖入数据：节点（场景 res://levels/main.tscn）：Player（CharacterBody2D，脚本 res://player.gd））
（拖入数据：属性 Player:position = (128, 64)（Vector2））
```

上限 1400 字符；文件、节点、数组最多列 12 项，超出显示“另 N 项”。

## 实现

- `agent_dock.h`：前向声明 `Node`，新增投放层、图标、标题、说明、预览成员，以及 `_can_drop_artifact`、`_drop_artifact`、`_update_artifact_drop_overlay`、`_show_artifact_drop_overlay`、`_artifact_context_text`、`_artifact_node_text`、`_artifact_object_reference`、`_artifact_value_text`。
- `agent_dock.cpp`：
  - `NOTIFICATION_DRAG_BEGIN` 读取 `get_viewport()->gui_get_drag_data()`，判断是否是可接收的产物并显示投放层；`NOTIFICATION_DRAG_END` 隐藏。
  - 投放层是 `top_level` 的 `Control`，铺满 Dock，`MOUSE_FILTER_STOP`，用 `set_drag_forwarding` 把 `can_drop/drop` 转发给 AgentDock；`NOTIFICATION_RESIZED` 时重新贴合 Dock 矩形。
  - 场景根、节点路径、脚本、资源类型、属性值和通用键值都转成中文上下文；路径、类名、字段名保持原文，方便 Agent 读回工程。
  - 拖入后 `_select_workbench_tab(0)` 回到对话页，`_insert_composer_text()` 追加到输入框并聚焦，不触发发送。

## 验证

- Windows editor 构建通过（`D:\godot-master\godot-master\build-g179.log`，无 C4458 局部变量遮蔽警告）。
- G179 真窗口拖放验收 18 项，0 失败：
  - `python tests/g179_artifact_drop.py --exe ... --shot-drop docs\evidence\g179\artifact-drop-overlay.png --shot-filled docs\evidence\g179\artifact-drop-filled.png --evidence-dir docs\evidence\g179`
  - 覆盖投放层显隐/覆盖 Dock、文件、资源、检查器属性、场景节点、通用 `animation_track` 数据、dock tab 拖拽忽略。
- G166 工作台布局 35 项，0 失败。
- G168 headful 聊天上下文 22 项，0 失败。
- G171 提供商设置 87 项，0 失败。
- G173 模型选择器 39 项，0 失败。
- `tools/check.py`：123 个工具、12 个能力位、167 个 Python 文件通过。

G179 必须用真窗口跑：无头模式下 `Window::_update_mouse_over` 在鼠标未进入窗口时不会更新目标控件，合成鼠标事件无法走完 `gui_find_control → drop_data` 链路；脚本已拒绝 `--headless`，避免把“无头跑不过”误判成功能失败。

## 证据

- `docs/evidence/g179/artifact-drop-overlay.png`：拖拽中的投放层，预览显示 `res://project.godot`。
- `docs/evidence/g179/artifact-drop-filled.png`：松手后输入框已填入上下文，状态提示已出现，未自动发送。
- `docs/evidence/g179/artifact-drop.log`：G179 探针完整日志。

## 边界

- Agent 停靠在主编辑器窗口时，Godot 内部拖拽数据可用；`make_floating()` 后的侧窗是独立 `Window`，Godot 内部 drag data 不跨 Window/Viewport，节点和检查器参数拖不过去。侧窗仍可用“带入”按钮取当前场景上下文。
- 这一轮接的是编辑器内部 payload，不处理操作系统桌面文件直接拖入编辑器窗口；桌面文件可以先放进 FileSystem 再从 `res://` 拖。
- 通用 payload 只做键值摘要；`property_array_element`、`skeleton_bone`、`audio_bus_effect` 等目前走通用键值，不保证每个字段都能还原成可操作语义。
- 没有改发送、模型、密钥、会话隔离或工具协议；拖入只是把数据变成输入框里的文本上下文。
