# G286 场景读取守卫与画面来源说明

日期：2026-12-10

目标：继续减少项目 Agent 对 `.tscn` 按 offset 分段读的次数，并回答“用的啥绘画工具 / 质量为什么低”。

## 结论先说

- `workspace.read` 读 `.tscn` 时现在只允许**一次成功文本读**；第二次同目标读取直接返回 `precondition_failed`，提示改用 `scene.query` / `workspace.search` / `scene.mutate`。
- 干净 PvZ 复跑仍由项目 Agent 自己完成：`status=done:stop`、中文总结、外部 `pvz_verify` **36 PASS / 0 FAIL**。
- 本轮 15 次记录到的工具调用（探针统计 16 次）。场景文本读取从 G285 的 2 次成功 + 2 次被拦截，降到 **1 次成功 + 1 次被拦截**；多出的调用主要是读 `repeater.tscn`、`card_repeater.tres`、`team_policy.json` 和用 `scene.query`/`workspace.search` 核对结构。
- `tools/check.py` 通过；G281 22/22、G201、G273 headless 继续通过。

## 代码改动

`engine/modules/agent/llm/llm_agent.cpp`：

- 新增 `_is_scene_text_target()`：识别 `.tscn` / `.scn`。
- 对 `workspace.read` 读场景文本，`repeat_limit = 1`；其他文本文件保持 2。
- 拦截返回 `precondition_failed`，`data.reason="scene_read_budget"`、`data.next_tools="scene.query, scene.mutate, workspace.search"`，消息明确说“停止按 offset 分段读 .tscn”。

这样模型第一次读场景后如果内容被截断，不会再换 offset 读第二段，而是先看场景结构或直接写。

## 真实模型结果

模型：`trae-cn/deepseek-v4.1-flash-max`，网关 `http://127.0.0.1:3425/v1/chat/completions`。

`chat_6` 工具分布（15 次记录）：

| 工具 | 次数 |
|---|---:|
| `workspace_read` | 5（其中 1 次被场景读取守卫拦截） |
| `scene_query` | 3 |
| `workspace_search` | 3 |
| `scene_mutate` | 3（1 次重叠错误后拆成 2 次成功） |
| `scene_save` | 1 |

关键过程：

- 第一次读 `level_1.tscn` 成功但内容被截断；第二次按 `offset=12000` 再读时被守卫拦截，返回“场景文件已读取 1 次……先用 `scene.query`”。
- 模型随后读 `repeater.tscn`、`card_repeater.tres`，用 `scene.query` 看节点结构、用 `workspace.search` 定位 `card_list`，再 `scene.mutate` 创建 `Repeater` 并更新 `card_list`。
- `scene_save` 批准后写盘；`scene_query` + `workspace.search` 回读确认，最终中文总结两处修改。
- `PVZ_CLEAN_STATE`: `phase=done`、`status=done:stop`、`tool_calls=16`；`PVZ_CLEAN_LEVEL_HAS_REPEATER=true`、`PVZ_CLEAN_LEVEL_CARD_LIST=true`；`PVZ_RESULT=PASS`。
- 外部真机验证：`PASS=36 FAIL=0`。

## 画面来源：没用绘画工具

你看到的“低质量彩虹块”不是 AI 画的，也不是产品里的场景画面：

- 执行舞台截图里的彩虹渐变来自 G273 测试夹具的 `res://g130_shot.png`。它是视觉回归测试用的**占位图**，专门让 mock 模型“读一张图”来验证预览卡；真实项目里预览来自编辑器视口截图。
- PvZ 那几张图来自 GitHub 教程工程 `01821/godot-pvz` 的原始贴图，由 `runtime.capture` 从 **800×600** 游戏窗口直接截取；第四张卡的双发豌豆也是原工程素材，不是生成图。
- 项目里没有用绘图模型生成这些截图；视觉链路是 `runtime.capture` / `editor.view screenshot`，不是文生图或图生图。

如果要把演示图也换成真实项目画面，应该改的是 G273 的占位图资产，而不是产品渲染逻辑。G287 已经把这处预览换成了真实 3D 视口截图（`g273_scene.png`），详见 `docs/evidence/g287/README.md`。

## 验证

| 项目 | 结果 |
|---|---|
| 构建 | `BUILD_EXIT=0` |
| `tools/check.py` | `checks: OK` |
| G281 | `RESULT passed=22 failed=0` |
| G201 | `G201_RESULT=PASS` |
| G273 headless | `G273_RESULT=PASS` |
| PvZ 干净重跑 | `done:stop`、36/36 PASS |

## 证据文件

| 文件 | 内容 |
|---|---|
| `clean-dialogue.md` | `chat_6` 的 27 条消息、15 次工具调用可读摘要 |
| `agent-chats-g286.json` | 完整聊天存档 |
| `pvz-clean-g286.log` | 干净重跑日志，含守卫拦截和最终中文总结 |
| `pvz-verify-g286.log` | 外部真机验证日志，36 PASS / 0 FAIL |

执行舞台和 PvZ 截图沿用 `docs/evidence/g285/`，因为本轮没有改 UI 渲染。
