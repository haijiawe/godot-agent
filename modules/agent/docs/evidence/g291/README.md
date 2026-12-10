# G291 证据：让项目内 Agent 从零做一个可玩的打砖块

## 这是什么

夹具 `tests/fixtures/g291-breakout-start/project.godot` 只有 588 字节：项目名、960×540、gl_compatibility。没有场景、没有脚本、没有 `run/main_scene`。驱动 `tests/g291_agent_game.py` 起一个真编辑器窗口，把中文规格发给编辑器里的真实模型 Agent，自动批准写/确认请求，然后**从外部独立验收**（不信模型自述）。

验收 12 条：`main_scene` 已声明、有 `.gd`、场景能打开、有根节点、`playtest.run` 能跑、`playtest_state` 已注册、按住右移后挡板 x ≥ +10、球位移 ≥ 4、砖块数在 0..24、分数 ==(24−砖块)×10、状态合法、PNG 截图写入。

## 三轮真实模型

| 轮次 | 模型 | 步数/调用 | 验收 | 结局 |
|---|---|---|---|---|
| run1 | `trae-cn/deepseek-v4.1-flash-max`（36 步） | 36 / 59 | **0/6**（无脚本、无场景） | 字节全卡在会话暂存层，模型 20 步在找 Dock 的「保留」按钮 |
| run2 | `auto/deepseek-v4.1-flash`（40 步） | 40 / 65 | **12/12** | 第 3 步就用 `changes.keep` 落盘；自己跑 `playtest.run` 两次、`runtime.capture` 截图、`runtime.command` 读到 `state:lose` |
| run3 | `auto/deepseek-v4.1-flash`（56 步） | 56 / 92 | **12/12** | 补齐 win/lose UI、重开、字体资源，最后在打磨 `runtime.ui` 时步数用完 |

run1 → run2 之间做的修复（`docs/292-staged-writes-and-changes-tools.md`）：新增 `changes.keep`/`changes.revert`、写/存回包带 `next`、`apply_staged_files` 后刷新编辑器文件系统、`mkdir` 接受 `path`、外部桥透传 `stage_writes`。工具面 127 → 129。

## 模型产物（run3）

`tests/fixtures/g291-breakout-model/` 是 run3 的原样产物（只删了 `.gd.uid` 的编辑器缓存目录）：

- `breakout/main.tscn`（1695 B）：Node2D 根 + Background/Bricks/Paddle/Ball/Hud/Message/Hint
- `breakout/main.gd`（7586 B）：自绘球体多边形、AABB 碰撞、24 砖、计分、`playing/win/lose`、空格重开、`playtest_state` 命令
- `breakout/ui_font.tres` + `project.godot`（`run/main_scene` 已指向该场景）

把这份产物单独拷到临时目录再跑验收：**12/12 PASS**（`python tests/g291_agent_game.py --skip-model --product tests/fixtures/g291-breakout-model`）。不是“只在原机器上碰巧能跑”。

## 截图

- `g291-model-play.png`：模型自己 `runtime.capture` 的游戏画面。深色背景、中文 HUD「分数 10 · 砖块 23」、右上「← → 移动挡板」、4×6 彩色砖块（右下缺一块＝刚被打掉）、球在右侧、挡板被按到右端。
- `g291-model-lose.png`：`lose` 分支。中文大字「失败」、HUD「分数 50 · 砖块 19」、右上「按空格重新开始」、砖块被打掉多块。
- `g291-playtest.png`：外部验收自己跑的那次 `playtest.run` 截图（13879 B），用来证明 PNG 确实由游戏进程写出。

## 对话存档

- `agent-chats-g291-run{1,2,3}.json`：ChatStore 原样拷贝。
- `dialogue-run{1,2,3}.md`：`tools/chat-dialogue.py` 生成的可读版（base64 替换成长度标记，参数与回包按长度截断）。

关键片段：

- run1 第 6/29/45/63/85 条：`staged:true, written:false` → 猜 UI → 点「全部保留」（无效）→ 点「审阅」→ 点 `ReviewKeep`（有效）→ `scene.save` 又进暂存；
- run2 第 18/19 条：回包带 `next:"call changes.keep …"`；第 21 条 `changes.keep` 返回 `applied:2, pending:0`；第 29 条自己发 `playtest.run`（8 步、120 帧、按右 45 帧）；
- run3 第 33–38 条：`runtime.run` 起游戏 → `runtime.capture`（`likely_blank:false`、`unique_colors:101`）→ `runtime.command` 读到 `state:lose`。

## 已知遗留（下一轮）

1. **步数用尽没有收尾**：三轮都没有模型自己的最终总结（`STATUS=max_steps`），run3 直到 56 步还在 `runtime.ui` 里核对 HUD。接近上限时应注入“剩余步数不足，先总结并停止”的系统提示。
2. **`runtime.ui` 是主要的“探测”手段**：run3 有 8 次，用来读控件文本/坐标。功能上正确，但成本高；可考虑 `runtime.ui` 的批量选择器（一次多 query）。
3. **`engine.object` 对 singleton 不友好**：模型想查 `AgentHost` 用了 4 步（`inspect` 要 handle、`read` 不是合法 action、`properties` 要对象）；`engine.classdb describe` 能查到，但 `AgentHost` 是内部类，信息量过大（19834 字符被截断）。
4. **`test.run` 的 async 边界**：本轮已加 `unsupported_coroutine` 与 Node 入树，但“测试脚本写 `await`”仍然完全不可用；模型改用 `playtest.run` 才对。
