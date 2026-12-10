# G284 干净 PvZ 重跑：项目 Agent 自己接完关卡

日期：2026-12-10  
目标：不再由主 Agent 补最后一行，让项目内 Agent 在干净会话里自己把第四张卡“双发射手”接进关卡，并记录它卡在哪、修复后是否真的换策略。

## 结论先说

- 项目 Agent 这次**自己完成**了关卡接入：`scene.mutate` 创建 `Repeater`、更新 `UI.card_list`、`scene.save` 写盘、再回读确认。
- 外部 `pvz_verify` 真机 **36 项 PASS / 0 FAIL**，包括关卡加载、第四张卡、卡片资源、双发子弹和真实种植。
- 它仍然以 `status=max_steps` 结束，最终 `assistant_text` 为空；任务做完了，但没有主动停下来用中文总结。这是下一轮要修的“完成判定”，不是本次关卡接入的失败。
- 主 Agent 本轮只做外部验证、截图和文档，**没有修改** `pvz-agent-clean-test` 里的任何项目文件。

> 后续 G285 已补上“完成判定”：真实模型在干净重跑中以 `done:stop` 结束并给出中文总结，同时把工具改成接受 `operation`、`parent_path`、`scene`、`node_name`、`path` 等自然字段。证据见 `docs/evidence/g285/README.md`。

## 这次改了什么

### 1. 让“只读循环”停下来

`engine/modules/agent/llm/llm_agent.{h,cpp}`：

- 统计 `read_tool_calls`、`write_tool_calls`、`write_ok_calls`、`read_only_streak`、`last_tool_name`、`last_tool_target`、`last_tool_ok`。
- 按 `工具名|目标` 统计读取次数；同一目标成功读取 2 次、且本回合还没有成功写入时，第三次读取直接返回 `precondition_failed`，明确要求改用 `workspace.write` 或 `scene.mutate`。
- 只有成功写入才清零 `read_only_streak` 和读取计数；失败的写尝试不再重置只读 streak。
- 系统提示增加硬规则：同一文件读 1–2 次就应动手；`apply_patch` 连续失败或文件较长时改用 `workspace.write` 整文件重写；已打开场景优先 `scene.mutate`。
- `state()` 暴露 `write_ok_calls`；`status=max_steps` 的 `stop_summary` 改为“写入尝试 N 次（成功 M 次）”。

### 2. 让执行舞台说清楚“做了什么”

`engine/modules/agent/visual/execution_presentation.cpp`、`engine/modules/agent/ui/agent_dock.{h,cpp}`：

- 工具组增加按类型计数，例如“读取文件 19 · 查找 14 · 修改场景 6 · 写入 1”。
- 每行工具增加参数提示，例如 `offset 150`、`"ChooseCardBg"`、`node_path`；`workspace.write`、`scene.mutate`、`scene.query`、`scene.save` 增加中文短标签。
- 舞台 meta 显示“读取 N 次 · 未写入”或“写入 N 次”；没有预览时明确写“本轮已读 N 次，还没有写入”。
- 窄栏预览从 148 px 缩到 96×56，提示改为“窄栏画面较小；点‘打开执行剧场’看大图”。
- 新增：待批准卡片出现时自动滚入视野，避免执行舞台占高后按钮落在折叠线以下。

## 真机重跑结果

干净 worktree：`E:\GitHub\我的项目\pvz-agent-clean-test`，detached HEAD `8d4f52f`，只把 `Scenes/levels/level_1.tscn` 回退到基线 `d9aa333`。

模型：`trae-cn/deepseek-v4.1-flash-max`，`max_steps=40`，`max_tokens=16384`，探针自动批准、不补任何一行。

| 指标 | 结果 |
|---|---|
| 最终状态 | `phase=done`，`status=max_steps`，`tool_calls=48` |
| 聊天记录 | `chat_4`，89 条消息，47 次记录的 tool call |
| 工具分布 | `workspace_read` 19、`workspace_search` 14、`scene_mutate` 6、`git_diff` 4、`scene_query` 2、`scene_open` 1、`scene_save` 1 |
| 写盘 | `scene.save` 自动批准后写入 `level_1.tscn` |
| 回读 | `PVZ_CLEAN_LEVEL_HAS_REPEATER=true`，`PVZ_CLEAN_LEVEL_CARD_LIST=true` |
| 外部真机验证 | **36 PASS / 0 FAIL**，`PVZ_RESULT=PASS` |

关键转折在对话第 62 行：模型第三次换 offset 读同一份 `level_1.tscn`，被守卫拦截：

> 同一目标已读取 2 次，仍没有成功写入。停止读取。下一步必须调用写工具……

它随后改口“系统阻止了继续读取”，开始尝试 `scene.mutate`。前三次参数不对（`operation` 缺 `op`、`create` 缺 `parent`、用了 `scene` 而不是 `scene_path`），第四次成功创建 `Repeater`；再用 `op=set`、`properties.card_list` 更新卡片列表；最后 `scene.save` 并回读。

关卡文件现在包含：

- `[ext_resource ... path="res://Scenes/Cards/Repeater/repeater.tscn" id="15_lpshy"]`
- `card_list = ["ChooseCardBg/CardUIList/SunFlower", ..., "ChooseCardBg/CardUIList/Repeater"]`
- `[node name="Repeater" parent="UI/ChooseCardBg/CardUIList" ... instance=ExtResource("15_lpshy")]`

## 可视化检查

截图：`g284-execution-stage.png`（完整右栏）、`g284-approval-card.png`（待批准卡片）、`g284-execution-theater.png`、`g284-execution-theater-2d.png`、`g284-execution-stage-inline.png`、`g284-agent-stage.png`。

已经清楚的部分：

- 右栏 560 px 完整可见；执行舞台三列（执行 / 画面 / 轨道）、彩色预览、`运行 4 个工具`、`全部完成`、`4/4 步 · 写入 2 次` 都在一屏内。
- 工具行能看到工具名、路径和结果状态；待批准卡片能看到“等待你的批准”、目标文件、`+1 -0`、批准后暂存/应用后的行为，以及“允许一次 / 总是允许 / 拒绝”三个按钮。
- 窄栏提示不再让用户误以为界面坏了，明确告诉用户点“打开执行剧场”看大图。

仍然不够好的部分：

- 舞台在 560 px 栏宽下只有约 250 px 给三列，正文 9–10 px，长路径仍要换行。
- `轨道` 列在简单任务里基本为空；应该在没有后续步骤时折叠，而不是留一块空面板。
- 工具行还不能点击展开完整参数和结果；失败原因只能看括号里的短标签。
- 模型完成后没有中文总结，舞台最后只剩工具列表，缺少“所以完成了什么”的一句话。

## 证据文件

| 文件 | 内容 |
|---|---|
| `clean-dialogue.md` | `chat_4` 的可读摘要，含读取拦截和 `scene.mutate` 参数修正过程 |
| `agent-chats-g284.json` | 完整聊天存档（533 KB，`chat_4` 为本次） |
| `pvz-clean-rerun.log` | 本次干净重跑的探针日志 |
| `pvz-verify.log` | 外部真机验证日志，36 PASS / 0 FAIL |
| `g284-execution-stage.png` | 执行舞台完整右栏 |
| `g284-approval-card.png` | 待批准卡片与三个按钮 |
| `g72-headful.log` | 审批 UI headful 回归，`G72_RESULT=PASS` |

## 复现

```powershell
# 1. 重置干净 worktree 的关卡到基线
git -C E:\GitHub\我的项目\pvz-agent-clean-test checkout 8d4f52f -- Scenes/levels/level_1.tscn

# 2. 起真实模型跑干净测试
powershell -ExecutionPolicy Bypass -File C:\Users\MSUser\AppData\Local\Temp\run_pvz_clean.ps1

# 3. 外部真机验证（必须危险档，才有 runtime.run）
& D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe `
  --editor --headless --path E:\GitHub\我的项目\pvz-agent-clean-test `
  --agent-allow-danger
```

## 剩余问题

1. **完成判定**：任务已经验证通过，模型仍继续调用工具直到 `max_steps`，最终没有中文总结。需要把“外部验证已通过”纳入可停止条件，或让 Agent 在成功回读后主动结束。
2. **`workspace.apply_patch` 的 `dry_run` 默认 true** 仍与模型习惯冲突；本轮只在提示词里优先 `workspace.write` / `scene.mutate`，没有改默认值。
3. **`scene.save` 序列化 churn**：会移除 `load_steps`、补 `uid`/`unique_id`、把 `card_list` 写成字符串数组；Godot 能加载，36 项验证也过，但 diff 有 192 行噪音。
4. **G72 headless** 的鼠标点击不进审批按钮；headful 通过。属于测试夹具的输入路径问题，不影响真实窗口，但应把 headless 用例改成直接触发按钮信号或显式滚动后再点。
