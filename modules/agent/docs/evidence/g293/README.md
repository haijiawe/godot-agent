# G293 证据：步数预算用尽时的答复

同一夹具（`tests/fixtures/g291-breakout-start`：只有 588 B 的 `project.godot`）、
同一任务（从零做一个 960×540 中文打砖块）、同一网关（`auto/deepseek-v4.1-flash`）。
每轮都留了原始 ChatStore 和由 `tools/chat-dialogue.py` 转出的可读对话。

| 轮次 | 文件 | 预算 | 状态 | 文本长度 | 说明了什么 |
|---|---|---|---|---|---|
| A | `agent-chats-g293-budget.json` | 36 | `max_steps` | 21 | 原始缺陷：验收分够了，用户只看到一句占位 |
| B | `agent-chats-g293-bound.json` | 10 | `done:summary` | 603 | 加了收尾轮但没清洗：模型把补丁当正文打印（`+++ b/breakout/main.gd`、`@@ -258,10 +258,15 @@`） |
| C | `agent-chats-g293-bound3.json` + `dialogue-bound3.md` | 10 | `done:summary` | 144 | 清洗生效，但模型写的是“我直接整文件重写这两个文件…”——下一步计划，不是总结 |
| D | `agent-chats-g293-bound4.json` + `dialogue-bound4.md` | 10 | `done:summary` | 2537 | 把收尾要求作为请求末尾的合成 user 消息后，输出①已完成 ②怎么验证 ③没做完 ④用户下一步 |
| E | `agent-chats-g293-full.json` + `dialogue-full.md` | 40 | `done:summary` | 2732 | 外部验收 **12/12 PASS**：模型独立做出可玩打砖块并自己收尾 |
| F | `agent-chats-g293-art.json` + `dialogue-art.md` | 40 | `done:summary` | 1962 | 允许素材的对照跑：也 12/12，**画面却是空的**——素材没导入（见下） |

## F 轮：为什么 12/12 的游戏画面是空的

`g293-art-before-import.png` 是模型自己截的"开局"：只有 HUD，砖块/挡板/球/背景全无。
`g293-art-after-import.png` 是**同一份产物**，只多了一步
`resource.import_settings {action:"import", paths:["res://breakout/art"]}`。

根因：写进 `res://` 的 10 张 PNG 没有 `.import` 侧车，游戏进程 `load()` 拿不到纹理。
模型试过导入，但把**目录**当路径传，工具回了一句相反的诊断
（`import source file does not exist — write the source file first`），它就去
`engine.relaunch` 了。修法见 `docs/293-step-budget-reply.md` §7，回归
`tests/g293_import_dir.py` 9/0。

## 做出来的是什么

E 轮（40 步、12/12）产物：960×540 深底打砖块。24 块砖 4 行×6 列（120×24、间距 8，
首砖 `[100,70]`、末砖 `[740,166]`，四行红/橙/绿/蓝），青色挡板 96×14 在 y=500，
球半径 6 斜 45° 出发，每块 +10 分；左上角中文 HUD「分数 N · 砖块 M」+ 操作提示
「← → 移动挡板 · R 重新开始」，中央「胜利」/「失败」，`R` 重开；`playtest_state`
命令返回 `{score,bricks_left,paddle_x,ball_x,ball_y,state}`。

模型自己跑出来的读数：`playing` 时 `{score:10, bricks_left:23, paddle_x:480,
ball_x:937.3, ball_y:365.1}`；清屏后 `win`、`score=240`、`bricks_left=0`、HUD
「分数 240 · 砖块 0」、中央「胜利」。

两张图都是这一轮模型自己 `runtime.capture` 存下的：`g293-play.png`（对局中）、
`g293-win.png`（通关）。

## 怎么复现

```powershell
# 假服务端回归（秒级，不需要真模型）
python tests\g293_step_budget.py            # 47/0
python tests\g293_scene_script_path.py      # 9/0，真引擎；scene.mutate 挂 res:// 脚本

# 真实模型（要本机网关）
python tests\g291_agent_game.py --model auto/deepseek-v4.1-flash `
  --max-steps 10 --timeout 900 --chat-dir docs/evidence/g293 --chat-name agent-chats-g293-bound4.json

# 把 ChatStore 变成可读对话
python tools\chat-dialogue.py docs\evidence\g293\agent-chats-g293-bound4.json -o out.md
```

D 轮另外暴露了两个工具缺口，已在同一轮补掉（`docs/293-step-budget-reply.md` §4）：
`scene.mutate` 不接受 `script:"res://..."` 路径、以及工具名解析失败被误报成
`policy_denied`。E 轮不再出现这两处卡点。

## 判据口径

`tests/g291_agent_game.py` 的 12 条验收全部由脚本**走 RPC 独立核对**，不看模型自述：
主场景已声明、`.gd` 存在、场景能打开、根节点数、`playtest.run` 能跑、
`playtest_state` 已注册、挡板右移 ≥10 px、球位移 ≥4 px、砖块数 0..24、
分数与砖块一致、状态是 `playing`、PNG 真的写出来。
