# G133 按会话的资源面板

## 目标

Workbench 在 G132 后只剩一个明确产品缺口：**按会话列出模型实际触碰过的文件**。目标是从当前 chat 的历史里提取场景、脚本、图片和普通文件，按最新优先展示，双击在编辑器文件系统中定位；外部 `llm_state` / `ui_state` 能读到同一份列表。

> 后续：[145-g139-resource-results.md](145-g139-resource-results.md) 已把提取从工具参数扩到工具结果；[146-g140-preview-cache.md](146-g140-preview-cache.md) 的 1600×900 fixture 让本测试 tree 结果多一条 `g140_large.png`，资源期望值为 6。

## 后端

`LlmAgent::resources()` 只扫描 assistant 的 `tool_calls`，不扫描工具结果：

- 参数键：`path`、`scene_path`、`resource_path`、`script_path`、`file`、`save_to`、`output_path`、`target_path`、`archive_path`、`restore_path`、`source_path`、`destination`、`dest`、`from`、`to`。
- 路径必须是 `res://`、`user://` 或绝对路径，且扩展名在白名单内（场景、脚本、图片、资源、文本、音频、模型、主题、字体等）。
- 只扫描会碰文件的工具前缀：`workspace.*`、`resource.*`、`script.*`、`git.*`、`project.*`、`export.*`、`image.*`、`mesh.*`、`curve.*`、`theme.*`、`localization.*`，以及 `scene.open/create/save`、`editor.scene.open`、`editor.view`。
- 每条输出 `{path, kind, tool, action, count}`；`kind` 为 `scene/script/image/resource/file`，`action` 为 `open/read/write/use`。
- 同路径按首次出现位置聚合，`count` 累加，`tool/action` 更新为最后一次；最终倒序（最新优先），截断 50 条。

`LlmAgent::state()` 增加 `resources` 字段；`AgentHost::llm_resources()` 绑定到 GDScript 和外部快照链路。

## Workbench

- 新增 `Resources` 页，排在 `Approvals` 之后、`Tasks` 之前。
- 控件：`ResourcesStatus`（空态/计数/定位反馈）、`ResourcesList`（`ItemList`，文本为 `[kind] path` 加 `tool · action · N 次`）。
- `item_activated` 调 `_open_resource(index)`：`res://` 路径走 `FileSystemDock::navigate_to_path()`；`user://` 或绝对路径只提示“不在项目资源目录内”。
- 列表只在 `JSON::stringify(resources)` 变化时重建，避免每帧清空选择。
- 会话切换后强制刷新 Workbench：`llm_new_chat` / `llm_select_chat` 末尾调用 `_refresh_dock()`。此前只在新 LlmAgent 加入 revision 和时刷新，切回旧会话时资源页会停在空列表；G133 首轮测试 `restored_list 0` 暴露了这一点。

## 验收

`tests/g133_resources.py` 起真实编辑器（headless）+ 确定性 SSE mock。mock 在同一 chat 依次读 `res://main.gd`、`res://main.tscn`、`res://g130_shot.png`，然后停止。探针断言：

`configured`、`asked`、`done`、`resource_count`、`scene_kind`、`script_kind`、`image_kind`、`resource_paths`、`state_resources`、`ui_state_resources`、`resource_controls`、`resource_list_count`、`resource_status`、`resource_open`、`new_chat`、`new_chat_empty`、`new_chat_list_empty`、`select_back`、`restored_resources`、`restored_list`。

结果：`G133_RESULT=PASS`，20 个 markers 全 PASS。回归：G132/G131/G130/G129/G75/G6/G9/G73 全 PASS；G6 另跑真窗口 `--headful`，7 个页签与全部 UI 断言 PASS；`tools/check.py` 117 tools / 12 capabilities / 141 Python files。

G6/G9 探针原来的 `tabs_six` 断言期望 6 个页签；新增 `Resources` 后改为 7 个。marker 名保留历史名称，断言内容已更新。

## 边界

- G133 当时只扫工具调用参数，不扫工具结果；G139 已扩到结果，并补同调用去重与预算。
- `from`/`to` 等通用键可能带来少量误报，扩展名白名单挡掉多数节点路径。
- 只支持 `res://` 定位；`user://`、绝对路径可见但不能在文件系统面板跳转。
- 最多 50 条；超长历史只保留最近触碰的路径集合。
- `resources()` 每次调用都重扫历史；UI 刷新按 revision 触发，外部反复读 `llm_state` 会重复计算。
- 没有“从面板移除条目”“按类型过滤”“批量打开”动作。

## 文件

- `engine/modules/agent/llm/llm_agent.h/.cpp`：资源提取与 `resources()`。
- `engine/modules/agent/agent_host.h/.cpp`：`llm_resources()`、会话切换刷新。
- `engine/modules/agent/ui/agent_dock.h/.cpp`：`Resources` 页、渲染与定位。
- `tests/g133_resources.py`、`tests/g126_plan_repair.py`、`tests/fixtures/g126-project/addons/g126_probe/plugin.gd`。
- `tests/fixtures/g6-project/addons/g6_probe/plugin.gd`、`tests/fixtures/g9-project/addons/g9_probe/plugin.gd`：页签期望。
- 证据：`docs/evidence/g133/`。
