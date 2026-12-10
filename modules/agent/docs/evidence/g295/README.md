# G295 证据：验收契约后的真实模型跑

## 1. 对照

| 轮次 | 契约 | 步数 | 工具调用 | 自测命令名 | harness 结果 |
|---|---|---|---|---|---|
| G294 run3 | 无 | 64 | 167 | `breakout_state`（自己起的名） | 5/9 |
| **G295 run1** | **开** | 64 | 99 | **`playtest_state`（契约里的名）** | **14/14** |

同一模型（`auto/deepseek-v4.1-flash`）、同一 `--brief art`、同一 harness（`tests/g291_agent_game.py`，14 条判据）；唯一变量是工程里多了 `res://.agent/acceptance.json`。

```
PHASE=done STATUS=done:summary
STEPS=64 TOOL_CALLS=99 IMAGES_SENT=6 APPROVALS=19
TRUNCATIONS=0
ACCEPTANCE ok=-1 retries=0 unmet=False
PIXEL_STATS={'likely_blank': False, 'mean_luminance': 0.173, 'unique_colors': 1024, 'non_empty_ratio': 1.0}
VERIFY passed=14 total=14
```

`ok=-1` 不是失败：这一轮 64 步用满，收尾走的是 `summary_only` 总结轮（那条路径本来就不宣称完成，不过契约门），所以门没被触发。契约这一次是**被遵守**而不是**被拦住**——更好的结果。门的拦截路径由 `tests/g295_acceptance.py` 的假模型用例覆盖（32/32）。

## 2. 模型怎么用契约的

从 ChatStore（147 条消息）里数出来：

- `project.acceptance` 调了 **3 次**：开工 `read` 一次，收尾前 `check` 两次；最终自查 `ok: true, errors 0`。
- `playtest.run` 调了 **4 次**，第一次就用了 `playtest_state`（`ready_marker` 也是它），没有出现 G293 那种"另起一个名字自测"。
- 源码里 `BRICK_ROWS := 4`、`BRICK_COLS := 6`，与 brief 的 4×6 一致（G294 run3 做成 7×5）。
- 三张卡：`files`/`main_scene`/`commands` 全是 error 级，模型一次就对齐了。

## 3. 画面

外部脚本另起编辑器、`playtest.run` 等 45 帧后截图（不依赖模型注册的命令）：

![g295-art-model](g295-art-model.png)

深空星云背景 + 4 行 × 6 列四色带高光砖、胶囊挡板、外发光球、中文 HUD「分数 0 · 砖块 24」。像素统计 `likely_blank=false`、`unique_colors=1024`（capped）、`mean_luminance=0.169`。

模型自己跑出来的两张（同一次会话内，导入已完成）：

![model-own-lose](g295-model-own-lose.png)

![model-own-particles](g295-model-own-particles.png)

第二张右下角是砖块碎裂粒子。

## 4. 过程中的两个发现

1. **外部重拍要先等导入**：第一次重拍时脚本删了 `.godot`，编辑器还在异步重导 PNG，游戏先启动，`load()` 拿到 null，画面只剩星空——砖块全隐形但 HUD 显示 24 块。之后改成"不删 `.godot` + 等 6 秒"，砖块就回来了。这不是产物的问题，是截图管线的时序问题，已写进 `tests/g295_acceptance.py` 的注释。
2. **`capture_not_blank` 仍然分不清"背景好看"和"砖块没画出来"**：G294 加这条判据是为了抓"素材没导入"，它抓不到"某个精灵没加载"。这一轮靠的是人眼看图 + 模型自己的截图。要机器判"砖块在场"，得加区域采样（例如砖块带内颜色方差），本轮未做，记为边界。

## 5. 文件

| 文件 | 内容 |
|---|---|
| `agent-chats-g295-art.json` | ChatStore 原样存档（147 条消息，275 KB） |
| `dialogue-art.md` | `tools/chat-dialogue.py` 生成的可读对话（92 KB） |
| `g295-art-model.png` | 外部脚本重拍的对局画面（本轮交付图） |
| `g295-model-own-lose.png` / `g295-model-own-particles.png` | 模型自己 `playtest.run` 截的图 |
| `tests/fixtures/g295-breakout-model/` | 产物归档（35 文件），`--skip-model --product` 复验 14/14 |

## 6. 复现

```powershell
# 真实模型（要网关 127.0.0.1:3425）
python tests\g291_agent_game.py --brief art --contract on --model auto/deepseek-v4.1-flash `
  --max-steps 64 --timeout 3000 --keep --chat-dir docs/evidence/g295 `
  --chat-name agent-chats-g295-art.json

# 产物复验（不需要模型）
python tests\g291_agent_game.py --skip-model --product tests\fixtures\g295-breakout-model

# 契约工具与收尾门（假模型，秒级）
python tests\g295_acceptance.py
```
