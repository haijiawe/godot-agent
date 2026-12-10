# G283 干净重跑：让项目 Agent 自己接关卡

日期：2026-12-10  
目的：回答“上一轮最后三处是 Doubao 补的，不能算 Agent 能力”。这次不补任何一行，只记录项目里的 Agent 自己做到哪、卡在哪。

## 测试设计

- 用 `E:\GitHub\我的项目\pvz-agent-clean-test`（从 `8d4f52f` 拉出的独立 worktree）。
- 只把 `Scenes/levels/level_1.tscn` 回退到基线 `d9aa333`；保留模型上一轮已完成的 6 个文件、卡片资源和卡片场景。
- 新建干净会话，不提供补丁、不提供行号，只说明目标和约束。
- 明确允许它用任何 workspace 工具，并明确写了 `.tscn` 可以整文件 `workspace.write`，避免上一轮“禁止整文件重写”的提示干扰。
- `max_steps=40`、`max_tokens=16384`、`auto_continue=true`。
- 探针只自动批准、`llm_keep_writes`、记录状态；不调用验证、不修改文件。

## 结果

`PVZ_CLEAN_STATE={"phase":"done","status":"max_steps","tool_calls":51}`，`PVZ_CLEAN_KEEP={"applied":0,"files":[]}`，关卡文件仍没有 `Repeater`，`card_list` 仍只有三项。

工具调用分布：

| 工具 | 次数 |
|---|---:|
| `workspace_read` | 33 |
| `workspace_search` | 10 |
| `scene_query` | 8 |
| 写类工具（write / apply_patch / scene.mutate） | 0 |

对话：93 条消息，模型 40 个 assistant 回合，最终 `assistant_text` 为空；没有给出“我完成了”或“我卡住了”的总结。模型反复读取同一关卡的不同偏移，`workspace.search` 结果多次因过长被截断，最后停在一次 `ui.gd` 越界读取。完整存档见 `agent-chats-clean.json`（`chat_2`），可读摘要见 `clean-dialogue.md`。

## 这说明什么

1. 上一轮的失败不能只怪 `apply_patch`：这次已经明确允许 `workspace.write` 整文件重写，模型仍然没有发起任何写操作。
2. 模型的主要问题是“只检查、不决策”：33 次 read、10 次 search、8 次 scene_query，信息已经足够，但没有切换到写工具。
3. `scene.mutate` 在工具列表里可用，模型一次也没用；说明它没有把“场景节点接入”映射到场景编辑工具，而是把任务当成文本文件搜索。
4. 长文件读取工具的结果截断会进一步加剧循环：模型不断换 offset 重读，缺少“已经读到关键段”的收敛判断。
5. `max_steps` 耗尽时没有最终总结，执行舞台也就没有可展示的结论。

## 可视化执行检查

截图：`agent-dock-during-clean-run.png`（完整窗口）、`agent-dock-visible.png`（只裁出实际可见的右栏 164 px，2 倍放大）、`agent-dock-crop.png`（右栏及邻近编辑器区域放大）。

### 更正：右栏没有被窗口裁掉

上一版把“1536×960 截图里右栏只露出 164 px”当成根因，这个判断是错的。PowerShell 按非 DPI-aware 方式捕获窗口，1536×960 是缩放后的位图，不是编辑器真实的逻辑尺寸。真实测量值：

- `DisplayServer.window_get_size()` = `(1920,991)`，`screen` = `(1920,1080)`。
- `Agent Dock` = `(560,876)`，`position=(1350,105)`，父级 `SideDockTabContainer=(570,931)`。
- `ExecutionStage` = `(253,865)`，`ChatBodyScroll=(560,585)`。

Dock 本身有 560 px 宽，没有被裁。真正拥挤的是 `ExecutionStage`：它继承父栏宽度后只剩 253 px，三列（执行 / 画面 / 轨道）在 560 px 的整栏里能放下，但在 253 px 的舞台区里挤成窄条。

### 仍然成立的问题

- 执行舞台只有工具名和路径，没有参数、结果摘要、成功/失败原因，也没有“为什么做这一步”。
- 工具组只显示“运行 5 个工具”，下面重复 `workspace.search` / `读取文件`，没有合并计数，也没有失败高亮。
- 模型没有输出 assistant 文本，所有步骤都是空白工具卡，舞台像日志而不是执行解释。
- 窄栏下预览图占掉大量高度，正文行被压到 9–10 px，长路径没有换行。

### 本轮已改（G284）

- 工具组增加按类型计数（如“读取文件 19 · 查找 14 · 修改场景 6 · 写入 1”）、参数提示和中文短标签。
- 舞台 meta 增加“读取 N 次 · 未写入”或“写入 N 次”；没有预览时显示“本轮已读 N 次，还没有写入”。
- 窄栏预览从 148 px 缩到 96×56，并提示“窄栏画面较小；点‘打开执行剧场’看大图”，不再隐藏预览。
- `status=max_steps` 的 `stop_summary` 改为“写入尝试 N 次（成功 M 次）”。

结论：信息架构方向对（执行舞台 + 工具列表 + 对话），但**当前密度仍不适合长期排查**。下一步应优先把舞台三列在窄栏下折叠成两列（执行 + 画面），把“轨道”移到展开后的执行剧场；工具行需要支持点击展开完整参数与结果。

## 源码来源

原工程是 GitHub `01821/godot-pvz`，一个 Godot 4.3 的植物大战僵尸复刻/教程工程。GitHub 直连 443 不通，当时用 `https://ghproxy.net/https://github.com/01821/godot-pvz.git` 代理克隆；基线提交记为 `d9aa333 baseline: 01821/godot-pvz`。
