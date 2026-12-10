# G291 Breakout 参考产物（仅用于验收链路自检）

这份产物**不是** Agent 交付物，也不是模型生成结果。它存在的唯一目的：

- 在真实模型跑之前，先把 `tests/g291_agent_game.py` 的验收代码（文件存在、场景可开、`playtest_state`、挡板位移、球位移、砖块/分数一致、PNG capture）跑成绿；
- 验收链路自身有 bug 时，能立刻归因到“驱动/工具”，而不是误判成“模型不会做”。

真实模型的产物落在临时工程或 `docs/evidence/g291/`，与这里无关。

## 内容

- `breakout/main.tscn`：极简 Node2D 根 + 脚本；其余节点由脚本在 `_ready` 创建，避免手写大段 `.tscn`。
- `breakout/main.gd`：960×540 打砖块；4×6 砖块、挡板 96×14、球半径 6；`playtest_state` 返回 `score/bricks_left/paddle_x/ball_x/ball_y/state`。
- `project.godot`：主场景指向 `res://breakout/main.tscn`。

## 自检命令

```powershell
python tests\g291_agent_game.py --skip-model --product tests\fixtures\g291-breakout-reference
```
