# G281 证据：真实模型生成 2D 文字 RPG

模型：`trae-cn/deepseek-v4.1-flash-max`（本机 3425 网关）。
工程：`tests/fixtures/g281-agent-rpg/`。
说明：`docs/280-g281-agent-tool-loop.md`。

## 生成

- `G281_STATE`：`phase=done`、`tool_calls=4`、`TEXT_RPG_DONE`。
- `G281_KEEP`：`applied=2`，`res://text_rpg/main.gd` 与 `main.tscn` 落盘。
- 场景解析/加载/根节点 `Main` 全 PASS；真游戏启动并打印 `TEXT_RPG_READY`。

模型原始产物在 `model-output/`：`main.gd` 约 12.7 KB，`main.tscn` 308 B。原始 `_victory()` 有一处 GDScript 运算符优先级错误（两段字符串拼接后再 `%`），导致 `%s` 未替换；当前夹具修了那一处括号，并把 `Glow` 改成径向渐变、开启 Story 裁剪、缩短胜利文案避免溢出，其他游戏逻辑未改。

## 交互

点击修复后最终回放：

- `G281_RESULT=PASS`、`G281_FAILURES=0`、无 WARN。
- 点击 `ChoiceA` 后 Story 变为“第 1 回合 / 守港人 12/12”。
- 连续攻击进入胜利结局，Story 为“守港人 轰然倒地”，游戏日志无 ERROR。

## 截图

开始画面（960×540 内容，1152×648 窗口）：

![开始](g281-generated-start.png)

点击“进入雾港”后的战斗：

![战斗](g281-generated-combat.png)

当前胜利画面（文案已修复）：

![胜利](g281-generated-victory.png)

模型原始产物的 `%s` 画面（保留为缺陷证据）：

![原始胜利](g281-model-victory-warn.png)
