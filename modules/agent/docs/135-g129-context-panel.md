# G129 Workbench 上下文面板补全

> 状态：**完成（本机真机验收）**。上下文面板此前只显示 token 预算、工程快照和裁剪理由；G129 把当前场景、选中节点、打开脚本、最近场景补进 `llm_context().ambient`，并让面板在打开时立即刷新。

## 1. 问题

`llm_context()` 一直有 `ambient`，但只有 project_root、mode、tier、visible_tools、chat_title、design_memory、task、edited_scene、edited_scene_root。路线图 3.1 的“上下文区”要求当前场景、选中节点、打开脚本、最近文件、token 预算，前四项没有数据。

另外 `_toggle_context()` 只切换可见性，不重新取上下文；如果在打开面板前切换了场景/选中节点，面板会显示上一轮的空快照。

## 2. 实现

`AgentHost::llm_context_ambient()` 在编辑器环境下新增：

| 字段 | 内容 | 上限 |
|---|---|---|
| `selected_nodes` | 当前编辑场景内选中节点的 `{name,type,path}`，path 相对场景根 | 8 |
| `selected_count` | 选中节点总数（含未展开的） | — |
| `open_script` | 当前脚本编辑器正在编辑的资源路径 | 1 |
| `open_scripts` | 脚本编辑器打开的资源路径 | 8 |
| `recent_scenes` | `EditorSettings` 项目元数据 `recent_files/scenes` | 8 |

`AgentDock::_render_context()` 在原始 JSON 前增加“编辑器上下文”摘要：选中节点、当前脚本、最近场景。`_toggle_context()` 打开面板时立即调用一次 `_render_context(host)`，不再等下一次受 revision 门控的刷新。

## 3. 验收

构建：

```text
EXIT=0  SECONDS=22.41
Linking Program bin\godot.windows.editor.x86_64.exe ...
Linking Program bin\godot.windows.editor.x86_64.console.exe ...
scons: done building targets.
INFO: Time elapsed: 00:00:14.62
```

`tests/g129_context.py` 起真实编辑器（headless）和 G126 fixture：

1. 打开 `res://main.tscn`；
2. 选中 `Main/Target`；
3. `edit_script("res://main.gd")`；
4. 写入 `recent_files/scenes` 元数据；
5. 断言 `ambient` 的 `edited_scene/selected_nodes/selected_count/open_script/open_scripts/recent_scenes`；
6. 按 `ContextToggle`，断言面板可见且文本包含 `Target` 与 `main.gd`。

结果：

```text
G129_PASS=configured
G129_PASS=scene_open
G129_PASS=target_present
G129_PASS=edited_scene
G129_PASS=selected_count
G129_PASS=selected_target
G129_PASS=selected_type
G129_PASS=open_script
G129_PASS=open_scripts
G129_PASS=recent_scenes
G129_PASS=context_controls
G129_PASS=context_panel_visible
G129_PASS=context_panel_text
G129_FAILURES=0
G129_RESULT=PASS
```

第一次 G129 运行暴露了 `ContextToggle` 不刷新、面板显示旧空快照的问题；`_toggle_context()` 增加即时 `_render_context()` 后通过。

回归：

| 检查 | 结果 |
|---|---|
| G126 计划修复/预算停止 | PASS |
| G127 停止卡重试 | PASS |
| G128 视觉开关 | PASS |
| G75 Workbench 卡片 | PASS |
| G6 Workbench | PASS |
| `tools/check.py` | 117 tools / 12 capabilities / 137 Python files，OK |

日志：`docs/evidence/g129/`。

## 4. 边界

- 只看当前编辑场景内的选中节点；其他打开场景的选中节点不汇总，路径是相对场景根，不是全局绝对路径。
- 只给路径和类型，不读取节点属性或脚本内容；需要内容仍要走工具。
- `open_script` 来自脚本编辑器当前资源；脚本编辑器未打开时为空。
- `recent_scenes` 只读 `recent_files/scenes` 元数据，可能是空或旧值；不主动扫描磁盘，也不覆盖 Godot 自己的维护逻辑。
- 每类最多 8 条，超出只保留 `selected_count` 的总数，不保证完整枚举。
- 不包含最近打开的非场景文件（脚本/资源）；这部分留给后续。
