# 291 从零做一个小游戏：真实模型 + 外部验收

## 为什么做这个

工具面到 G289 已经是 127 个，但大部分回归是“脚本调工具、断言回包”。这测的是**工具本身**，
测不到“模型会不会用、用起来顺不顺”。所以这一轮换判据：给真实模型一个只有 `project.godot`
的空工程，让它从零做一个能玩的打砖块，验收**由外部脚本**跑（不看模型自述）。

## 夹具与判据

`tests/fixtures/g291-breakout-start/project.godot`（588 B）：项目名、960×540、
`gl_compatibility`、`flush_stdout`。没有场景、没有脚本、没有 `run/main_scene`。

`tests/g291_agent_game.py` 做的事：起一个 headful 编辑器（`V2Engine`），配置模型与
300 s 整请求超时，把中文规格发进编辑器内的 Agent，自动批准 `pending_approval`，
然后外部独立验收 12 条：

| 判据 | 判什么 |
|---|---|
| `main_scene_declared` | `project.godot` 的 `run/main_scene` 指向真实存在的 `.tscn` |
| `gd_scripts_exist` | 项目里有非空 `.gd` |
| `scene_opens` | `editor.scene.open` 成功、根节点数 > 0 |
| `playtest_ok` | `playtest.run` 成功、有帧数据 |
| `playtest_state_registered` | 被测项目注册了 `playtest_state` 命令（不是只跑不报） |
| `paddle_moves_right` | 按住右移 45 帧后挡板 x 位移 ≥ 10 |
| `ball_moves` | 球位移 ≥ 4 |
| `bricks_in_range` | 砖块数 0..24 |
| `score_matches_bricks` | 分数 ==(24−砖块)×10 |
| `state_playing` | 状态是 `playing/win/lose` 之一 |
| `capture_written` | 截图为真 PNG 且 ≥ 200 B |

## 三轮

| 轮次 | 模型 | 步数 | 验收 | 断在哪 |
|---|---|---|---|---|
| run1 | `trae-cn/deepseek-v4.1-flash-max` | 36 | 0/6 | 字节全卡在暂存层；20 步在猜 Dock 按钮 |
| run2 | `auto/deepseek-v4.1-flash` | 40 | 12/12 | 收尾时在 `test.run` 的 `await` 上打转 |
| run3 | `auto/deepseek-v4.1-flash` | 56 | 12/12 | 打磨 win/lose UI 时步数用尽 |

run1 的根因是 G292 修的那条：`workspace.write` 返回 `staged:true,written:false`，
但工具面没有“应用暂存”的入口，只能靠 Dock 的「保留」。修完 `changes.keep` 之后，
run2 第 3 次写文件就用上了，见 `docs/292-staged-writes-and-changes-tools.md` §4.1。

## 这轮补的参数/环境摩擦

| 模型原文 | 补法 |
|---|---|
| `project_setting` 的 `value` 给字符串 → `expected object, got String` | 接受标量 |
| `workspace.read path="."` → `path must name a file` | `.`/`res://` 解析为项目根 |
| `test.run` 里 Node 脚本 `get_tree()` 为 null | Node 先挂 `SceneTree::get_singleton()->get_root()`，调用后摘除 |
| `test.run` 里 `await` 返回 `GDScriptFunctionState`，被判 `passed:false` | 返回 `unsupported_coroutine` + `fix`（改用 `playtest.run`） |
| `workspace.batch` 的 `mkdir` 只认 `to`，模型写 `path` 白丢一步 | `path` 作为别名 |

## 产物

`tests/fixtures/g291-breakout-model/`：run3 原样产物（`main.gd` 7586 B、`main.tscn` 1695 B、
`ui_font.tres`、`project.godot`）。拷出来后单独验收仍然 **12/12**，证明它不依赖原临时目录。

`docs/evidence/g291/`：三轮 ChatStore、可读对话、README、三张截图（模型自己截的
`playing`/`lose` 画面 + 外部验收截的那一张）。

## 已知遗留

1. **步数用尽没有收尾**：三轮都没模型自己的最终总结（`STATUS=max_steps`）。应在剩余
   步数不足时注入“先总结并停止”，否则真实用户的会话会停在一半。**已由
   [293](293-step-budget-reply.md) 修掉**：`wind_down_steps` 提前叫停 + `summary_turn`
   补一次纯文本收尾轮 + 确定性预算行；G293 的 40 步复跑仍是 12/12，且这次模型写出了
   2732 字结构化收尾。
2. **`runtime.ui` 是唯一可靠的“读界面”手段**：run3 用了 8 次；缺一次多控件查询的批量接口。
3. **`engine.object` 查单例绕**：4 步才拿到 `AgentHost`；`engine.classdb describe` 对内部类
   输出过长（19 KB 被截断）。
4. **`test.run` 不支持协程**：已明确报错，但“写测试脚本”这条路对模型仍不友好。

## 复跑

```
python tests/g291_agent_game.py --endpoint http://127.0.0.1:3425/v1/chat/completions \
  --key test --model auto/deepseek-v4.1-flash --max-steps 56 --keep

# 只验产物、不起模型
python tests/g291_agent_game.py --skip-model --product tests/fixtures/g291-breakout-model
```
