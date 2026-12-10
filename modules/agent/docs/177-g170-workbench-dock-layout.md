# G170 — Workbench 右栏停靠、Agent 布局预设与分页设置

G169 的 Agent 侧窗是独立高层窗口，和编辑器主窗并排时需要用户自己摆位置。G170 把默认形态落到编辑器自己的停靠系统里：Agent 作为右栏一个全高页签，用户也可以把“智能体”标签拖到顶部主屏，或切换成命名布局。

## 1. 默认停靠

`AgentDock` 的默认槽位从 `RIGHT_BL` 改为 `RIGHT_UL`，与检查器/信号/分组同一排页签：

```cpp
set_default_slot(EditorDock::DOCK_SLOT_RIGHT_UL);
set_available_layouts(
    EditorDock::DOCK_LAYOUT_VERTICAL |
    EditorDock::DOCK_LAYOUT_HORIZONTAL |
    EditorDock::DOCK_LAYOUT_FLOATING |
    EditorDock::DOCK_LAYOUT_MAIN_SCREEN);
set_custom_minimum_size(Size2(560, 300));
```

效果：

- 默认右栏的页签是“检查器 / 信号 / 分组 / 智能体”，Agent 占整列高度，不再压在检查器下方；
- 最小宽度 560（G232 从 G170 的 520 提升，对齐 cockpit 设计稿的 560 px 右栏），避免 G169 之前的 197 px 挤压；
- 支持竖排、横排、浮动、主屏四种布局，可以拖到顶部与 2D/3D/脚本并列。

Godot 会记住每个项目已保存的 dock 位置。只改默认值不会搬动旧布局；遇到仍显示在检查器下方时，加载 `[Agent]` 预设或手动把“智能体”标签拖到右上角。

## 2. `[Agent]` 命名布局

用户级配置 `%APPDATA%\Godot\editor_layouts.cfg` 增加 `[Agent]`：

| 项 | 值 |
|---|---|
| 左上 | `Scene,Import` |
| 左下 | `Inspector,Signals,Groups,FileSystem,History` |
| 右侧 | `智能体` |
| 左栏宽度 | 430 |
| 右栏宽度 | 416 |

在编辑器菜单“编辑器 → 编辑器布局 → Agent”切换。这个布局把检查器放到左下，文件系统与检查器共用页签，右侧 Agent 全高常驻；代价是检查器变窄、文件系统不再常驻。布局副本见 `docs/evidence/g170/agent-layout.cfg`，实际效果见 `docs/evidence/g170/agent-layout-left-inspector-wide.png`。

## 3. 设置窗分页

原设置窗是 620×1000 的单页 `AcceptDialog`，所有参数堆在一起；模型未配置时 `_send_chat()` 还会自动弹窗。

现在：

- 窗口改为 640×700；
- `settings_tabs` 分三页：`连接` / `对话` / `模式与缓存`，每页由 `ScrollContainer` 包裹；
- `连接` 只放接口地址、模型名、降级模型、接口密钥，并提示“只需要填接口地址、模型名和接口密钥；其余参数可先保持默认”；
- `对话` 放最大步数、上下文预算、视觉证据、每步/每轮图片上限、每分钟请求、会话成本预算；
- `模式与缓存` 放缓存开关/TTL/条数/统计/清空、模型能力、工作模式、权限档位、团队策略；
- `_send_chat()` 未配置模型时不再自动弹窗，只在 `chat_status` 提示先点“设置”。

实测窗口 671×747（含边框），见 `docs/evidence/g170/settings-tabs-dialog.png`。

## 4. 验收

| 项 | 结果 |
|---|---|
| 引擎构建（`module_agenthost_enabled=no module_agent_enabled=yes`） | 通过 |
| `tools/check.py` | 123 tools / 12 capabilities / 164 Python 文件，`checks: OK` |
| G166 Workbench 布局 | 38 项，0 失败 |
| G168 对话上下文 | 22 项，0 失败 |
| 设置窗 | 三页签与尺寸截图确认；未做自动化断言 |

## 5. 已知边界

- 设置窗是独立子窗口，`PrintWindow` 截编辑器主窗时不会包含它，需要单独截窗口；
- `[Agent]` 预设只写用户级配置，换机器或删 `editor_layouts.cfg` 后需要重新写入；
- 旧项目若保存过 `editor_layout.cfg`，默认值不会覆盖已保存布局。
