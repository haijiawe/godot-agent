# G175 Agent 前端：引擎原生游戏开发工作台

## 背景

G174 修完聊天区的气泡、Markdown 和工具卡之后，Agent 侧窗仍然是“通用工作台”的形态：18 px 品牌字、8 个纯文字页签、静态能力卡，和 Godot 编辑器本身的工具栏/检查器不像一套东西。用户的诉求是把它打磨成游戏开发者愿意常驻在右栏的工具，而不是一个套在引擎里的聊天 SaaS。

这一轮不做全量重写。8 页签、会话、团队、审批、任务这些已经验证过的能力保留，改的是**每天第一眼看到的部分**：头部、导航、编辑器上下文、游戏开发动作和输入区。

## 改动

### 1. 头部和导航回到编辑器尺度

- 品牌字 18 → 15 px，kicker 从“工作台”改为“游戏开发”，头部内边距 8 → 6 px。
- Dock 标签图标从 `Terminal` 改为 `Node3D`，和场景/节点工作流一致。
- 8 个 `WorkbenchNavButton` 全部加 Godot 编辑器主题图标：`Output / Groups / StatusWarning / Folder / FileList / History / StatusError / Edit`。
- 按钮、输入框、Tab、ItemList 圆角统一收到 3–5 px，输入框内边距 9 → 7 px；保留蓝色强调色，但不再用大圆角卡片感。

页签标题和节点契约不动：仍是 `对话 / 团队 / 审批 / 资源 / 任务 / 活动 / 问题 / 差异`，`WorkbenchTabs` 的 tab bar 继续隐藏，`WorkbenchNav` 仍是 8 列单行。

### 2. 当前工程上下文条

聊天页新增 `GameContextBar`，两行：

```text
场景  main.tscn                                   [刷新] [带入]
选中 玩家、相机 +2 · 脚本 player.gd
```

数据直接来自编辑器，不经过 LLM：

- `EditorInterface::get_edited_scene_root()` → 场景路径；未保存场景显示根节点名。
- `EditorInterface::get_selection()->get_full_selected_node_list()` → 选中节点；UI 只显示前两个名字，Tooltip 里保留完整相对路径和类型。
- `ScriptEditor::get_current_editor()->get_edited_resource()` → 当前脚本路径。
- `刷新` 重新读取；`带入` 把 `（工程上下文：工程 X；场景 res://...；选中 ... · 脚本 ...）` 追加到输入框。
- `AgentDock::refresh()` 在聊天页每次刷新时重读上下文，切换场景/选中节点/脚本后不需要重启侧窗。

### 3. 六个游戏开发动作

`GameToolbar` / `GameActions` 放在上下文条下方，一行 6 个按钮：

| 按钮 | 图标 | 填入输入框的意图 |
| --- | --- | --- |
| 场景诊断 | `Node3D` | 节点树、脚本挂载、信号、碰撞/导航/材质引用 |
| 修复脚本 | `Script` | 复现编译/运行错误，定位根因并修复 |
| 生成玩法 | `Add` | 玩家控制、碰撞、目标、胜负、重开的最小切片 |
| 运行试玩 | `Play` | 跑 10 秒，收集错误、警告、帧时间、截图 |
| 资源体检 | `Folder` | 丢失引用、未使用资源、导入设置、循环依赖 |
| 导出构建 | `Save` | 检查导出预设，构建 Windows 包并在干净目录启动 |

按钮**只填入输入框，不自动发送**。这样开发者可以先改提示词，再决定是否让 Agent 动场景。每个 Tooltip 都写明“填入输入框：...”，避免点完不知道发生了什么。

### 4. 空状态改成工程入口

- 标题“从当前工程开始”，说明改成“读场景、改脚本、跑游戏，并把改动和验证留成卡片”。
- 4 个 `ChatEmptyChip` 从“读代码/改场景/跑构建/开游戏”改成“场景怎么了 / 脚本报错 / 加个玩法 / 跑起来看”，每个卡片加透明覆盖按钮，点击直接填入对应动作。
- `ChatEmptyGrid` 仍是 2 列 4 个子项，满足 G166 的节点数量断言。

## 验证

- Windows editor 构建：`BUILD_EXIT=0`（`g175-build5.log`，42.86 s）。
- G166 布局回归：`G166_CHECKS=35`、`G166_FAILURES=0`、`G166_RESULT=PASS`。新增 5 项：
  - `game_context_bar_present`
  - `game_context_labels`
  - `game_action_count`
  - `game_action_prompt`（点击“生成玩法”后输入框含“工程上下文”和“可玩”）
  - `game_context_attach`（点击“带入”后输入框含“工程上下文”）
- G168 无头核心链路：模型配置、聊天历史、跨页上下文条 4 项全 PASS；`shot_team_saved` / `floating_window_opened` / `sidecar_window_wide` / `shot_float_saved` 在无头渲染下失败，属于已知的 headful-only 检查，本轮没有启动 GUI 复跑。
- `tools/check.py`：`tool-contracts: OK (123 tools, 12 capabilities)`、`python syntax: OK (166 files)`。

## 明日真机验收清单

1. 用 demo 工程打开编辑器，确认 Agent 右栏在 560 px 宽时头部、上下文条、6 个动作不换行、不裁切。
2. 切换场景、选中 1 个和 3 个节点、打开/关闭脚本，点“刷新”，确认三行信息跟着变。
3. 点 6 个动作，确认输入框里是“场景 + 选中 + 脚本”的完整上下文；改几个字后回车，确认模型能正常回复。
4. 在空会话点 4 个卡片，确认能填入对应提示词。
5. 重启编辑器，确认模型地址、模型名、密钥没有被这轮 UI 改动影响；设置页仍能回填磁盘值。

## 边界

- 没有改模型提供商、端点、密钥、会话存储或工具协议。
- 没有启动真实 GUI，也没有新增截图；按用户要求留到明天真机验证，文档不伪造视觉证据。
- 8 页签标题、`ChatEmptyGrid` 4 子项、`ChatComposer`、页面标题等 G166/G6/G157/G168 契约保持不变。
