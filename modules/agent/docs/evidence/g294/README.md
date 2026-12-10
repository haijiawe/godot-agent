# G294 证据：工具面修完之后，真实模型到底能不能做出有画面的游戏

这一轮的证据分三块：① 四个"schema 说了但做不到"的洞 + 三个复跑时才暴露的洞，各自有回归；② 真实模型三次跑（前两次失败的样子也留着）；③ 产物截图与实际像素统计。

## 1. 真实模型三次跑

同一份 `--brief art`（玩法与 G291 相同，只额外要求"好看"+ 允许素材），同一个网关模型 `auto/deepseek-v4.1-flash`。

| 轮次 | 预算 | 结果 | 卡在哪 | 事后判断 |
|---|---|---|---|---|
| run1（修复前） | 40 步 | `done:length`，2 步结束，8 条判据只跑 8 条、过 1 条 | `agent.team` 回 `unsupported` 后，模型把 **16384 个输出 token 全花在隐藏思考**（网关 usage：`reasoning_tokens=16384`），正文与工具调用均为 0；旧循环把它当正常回答，留下空 assistant 消息并结束 | 循环缺陷，已修（`max_truncation_retries` + 中文 nudge + 空正文不落消息） |
| run2 | 40 步 | 0/8 通过，114 次调用 / 88 次写入成功 | 画了 9 张 PNG，但全部没有 `.import`；`playtest` 起不来；`game.gd` 一直停在暂存层 | `canvas.export` 不导入（已修：导出即同步导入）；读回被外层裁到 3000 字符，7 KB 脚本看起来"没写完"，模型连着重写 4 次（已修） |
| run3 | 64 步 | **5/9 通过**，167 次调用 / 42 次审批 | `playtest_state` 没注册：模型自己起名 `breakout_state`，违反 brief 第 7 条；砖块做成 7×5=35 块而非 4×6=24 | **模型侧**偏离规格，不是工具缺陷 |

run3 已通过：主场景声明、脚本存在、场景可开、场景根节点、`assets_imported`（9 张 PNG 全部有 `.import`）。
run3 未通过：`playtest_ok`（`game command is not registered`）、`playtest_state_registered`、`capture_written`、`capture_not_blank`（因 playtest 失败而没有截图）。

## 2. 画面证据

`g294-art-model.png` 是事后外部自己起游戏、等 150 帧、按 60 帧 `ui_right`、再截图得到的（不依赖模型注册的命令）：

- 深空星云背景 + 星点、四色砖块带高光、青色胶囊挡板带亮边、中文 HUD「分数 40 · 砖块 31」
- `runtime.capture stats`：`likely_blank=false`、`unique_colors=1024`（capped）、`non_empty_ratio=1.0`、均亮度 0.139

也就是说：**素材链路已经通了**（画 → 导出 → 自动导入 → Sprite2D 真出画）。剩下的 4 条红是模型没按 brief 注册 `playtest_state`、砖块行列也做错，不是引擎画不出来。

## 3. 回归

| 套件 | 结果 |
|---|---|
| `tests/g294_tool_ergonomics.py` | 31/0（engine.object 单例/节点、apply_patch 五种形态、runtime 起停与按 path inspect、canvas 导出即导入、agent.team 有中文出口） |
| `tests/g294_truncation.py` | 9/0（假网关连发 `finish_reason=length`：重试走 user 消息、历史里没有空 assistant、预算用完有可读说明） |
| `tests/g293_step_budget.py` | 47/0 |
| `tests/g292_changes_tools.py` | 16/0 |
| `tests/g83_schema.py` | 20/20 |
| `tests/g293_import_dir.py` | 9/0 |
| `tests/g293_scene_script_path.py` | 9/0 |
| `python tools/check.py` | OK（129 工具 / 211 Python 文件） |

## 4. 文件

| 文件 | 说明 |
|---|---|
| `agent-chats-g294-art.json` | run3 的 ChatStore 原样存档（192 条消息）。**注意**：驱动的旧版选档逻辑按 mtime 取到过一个 604 字节的空档，已改成"优先取有消息的档" |
| `dialogue-art.md` | 同一份对话的可读化（`tools/chat-dialogue.py`） |
| `g294-art-model.png` | run3 产物的实机截图（外部外部验收脚本自己起游戏拍的） |
| `probe-chats.json` | 抓 `finish_reason=length` 时的探针会话（8 条），保留作根因证据 |
| `tests/fixtures/g294-breakout-model/` | run3 的模型产物（27 个文件 / 121 KB，含 9 张 PNG 与 `.import`），可用 `--skip-model --product` 复验 |
