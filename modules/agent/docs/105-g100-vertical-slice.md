# G100 可玩垂直切片：Null Signal

> 状态：**实现并通过自动验收，未达专业发行下限**。2026-12-03，真游戏进程 headless 50/0、真窗口 53/0、无作弊机器人 10/0（3 次通关）；工具面仍 117 / 12 能力位，未新增产品工具。

## 1. 为什么做这一关

G99 之前，v2 能证明的是“工具很多、任务能跑”，不能证明“做出来的游戏有人愿意玩”。G100 把产品下限换成一个**可玩的垂直切片**：从空工程启动，标题页进入，三波战斗，Boss，胜利/失败，存档与设置，全程无脚本错误。

这不是“做一个完整游戏”。它刻意选择 **2D 俯视角、无外部美术、无外部音频**：

- 所有画面由 `_draw()` 图元组成，没有贴图/字体/模型依赖；
- 音效在运行时合成为 WAV，音乐是程序化循环；
- 状态可被命令面读取，才可能做独立断言，而不是靠截图“看起来像”。

3D 原始几何版本没有做。2D 的确定性更高，能把验收压到“帧、状态、分数、波次、HP”上，先证明玩法闭环，再谈 3D 表现。

## 2. 切片内容

### 2.1 流程与操作

| 项 | 实现 |
|---|---|
| 流程 | 标题 → 开始/继续 → 三波战斗 → 胜利或失败 → 重试/回标题 |
| 移动 | WASD / 方向键，加速度与摩擦 |
| 射击 | 自动锁定最近敌人，按住不需要开火键 |
| 冲刺 | `Space` / `Shift`，冷却 + 无敌帧 |
| 暂停 | `Esc`，暂停面板可继续、重开、回标题 |
| 设置 | 主音量 0..1、屏幕震动开关，写入 `user://g100_settings.json` |
| 存档 | 检查点写入 `user://g100_save.json`，标题页“继续”恢复波次与分数 |

### 2.2 战斗内容

| 敌人 | 行为 | HP | 接触伤害 |
|---|---|---|---|
| Chaser | 直线追击，带群体分离 | 70 | 8 |
| Spitter | 保持距离，发射慢速弹 | 90 | 8 |
| Brute | 慢速高血量，撞击压力 | 230 | 16 |
| Warden | 第三波 Boss，环形弹幕 + 召唤 | 1600 | 20 |

三波配置：wave 1 七个 Chaser；wave 2 九个 Chaser + 三个 Spitter；wave 3 四个 Chaser + 两个 Brute + 两个 Spitter + 一个 Warden。击杀加分，掉落修复（+28 HP）与超载（6 秒强化）；有受击闪屏、屏幕震动、粒子、飘字、HUD 波次横幅。

### 2.3 表现与音频

- 深色网格场、玩家三角机体、敌人几何轮廓、弹幕与拾取物高对比配色；
- 运行时合成三种音效（射击、受击、拾取）与一段循环音乐，不依赖 `.wav/.ogg` 资源；
- `1280×720`、GL Compatibility，真实窗口 60 fps。

![G100 真窗口 gameplay](evidence/g100/g100-gameplay.png)

上图为 wave 3 开始时的真窗口截图：HUD、Warden、Chaser/Spitter、掉落物与玩家机体都在场。

## 3. 运行时与引擎侧改动

G100 没有新增工具，只在已有 runtime 能力上修了三个真实缺口。

### 3.1 GUI 注入的奇异变换兜底

`runtime.ui.click` 在 headless + `window/stretch/mode="canvas_items"` 下会命中：

```text
Transform2D::affine_invert det == 0
```

原因是 headless DisplayServer 报告 0×0 窗口，根视口的 final transform 变成奇异矩阵。修法分两层：

- 游戏夹具在 `_ready()` 检测 `DisplayServer.get_name() == "headless"`，把根窗口 `content_scale_mode` 设为 `CONTENT_SCALE_MODE_DISABLED`；真实窗口仍保留设计好的拉伸；
- `engine/modules/agent/runtime/runtime_server.cpp` 新增 `_send_gui_event()`：当根视口 final transform 行列式为 0 时，改用 `push_input(event, true)` 注入本地坐标，避免 `runtime.ui.click` 静默失效。`runtime_server.h` 增加声明。

### 3.2 低帧率子弹穿透

子弹原先逐帧做点距离检测。低 FPS 时单步位移可能超过“子弹半径 + 目标半径”，目标不掉血。`projectile.gd` 增加 `_segment_hits()`，用上一帧到当前帧的线段做扫掠碰撞，玩家与敌人双方都受益。

### 3.3 击杀回调顺序

`enemy.gd` 原先把 `dead = true` 放在 `game.on_enemy_killed(self)` 之前；回调开头又有 `if enemy == null or enemy.dead: return`，导致敌人消失但永不加分、不掉落。改为由 `on_enemy_killed()` 自己拥有 `dead` 标志。这个问题是自动验收抓到的，不是肉眼发现的。

## 4. 验收

### 4.1 功能验收

`tests/g100_vertical_slice.py` 用 15 个游戏命令驱动，覆盖：

- 标题按钮点击、开始、移动、自动射击生成子弹与伤害、击杀加分；
- 冲刺、无敌帧、暂停/恢复；
- 存档/读档、设置写入；
- wave 1→2→3、Boss 出现、胜利、失败/重试；
- `runtime.metrics` 帧时间、正常退出、无 `SCRIPT ERROR`、无 `ERROR:`。

命令：

```powershell
python tests/g100_vertical_slice.py --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe
python tests/g100_vertical_slice.py --exe ... --headful
```

结果（2026-12-03，最终构建）：

| 模式 | 断言 | 结果 | 证据 |
|---|---|---|---|
| headless | 50 | 0 失败 | `%TEMP%\g100-final-headless.log` |
| 真窗口 | 53 | 0 失败 | `%TEMP%\g100-final-headful.log` |

headless 指标 p95 约 1.19 ms；真窗口 60 fps，p95 16.816 ms、avg 16.71 ms、max 16.816 ms。真窗口额外验证 `runtime.capture` 生成 1280×720 PNG（37,795 bytes，非空白）。

### 4.2 无作弊通关

`tests/g100_playthrough.py` 不调用 `spawn/clear_wave/force_wave/damage_player/save/load`，只用 `runtime.input` 的移动与冲刺，机器人做放风筝 + 近身冲刺，断言：

- 最终 `phase=victory`、`wave=3`；
- HP > 0、分数 > 0；
- 击杀数与掉落被实际触发；
- 运行时长落在 15–120 秒；
- 没有 `SCRIPT ERROR` / `ERROR:`。

最终构建连续 2 次通过，加上调平衡前共 5 次通关：

| 运行 | 时长 | 结束 HP | 分数 | 结果 |
|---|---|---|---|---|
| 首次 | 37.07 s | 84 | 10,420 | PASS |
| 复测 1 | 46.24 s | 88 | 10,420 | PASS |
| 复测 2 | 35.70 s | 64 | 10,420 | PASS |

日志：`%TEMP%\g100-final-play-1.log`、`%TEMP%\g100-final-play-2.log`。这说明切片不是“摆着好看”，而是真的能从标题打到胜利。

### 4.3 仓库门

```text
tools/check.py: tool-contracts OK (117 tools, 12 capabilities)
               python syntax OK (111 files)
CHECK_EXIT=0
```

## 5. 这一关暴露的测试问题

`runtime.step(N)` 不是严格等待 N 帧：RPC 响应晚于目标帧时它会立即返回。固定 `step(28)` 实际可能只推进极少物理帧，导致“无敌帧还没结束”“子弹还没命中”这类假失败。

验收改成 `wait_state(predicate, max_frames)`：按真实状态等待，例如等 `dash_active=false`、等子弹命中、等敌人死亡、等波次推进。这是 G100 最重要的测试方法修正，后续运行时验收都应沿用。

## 6. 已知边界

- **内容量仍短**：机器人 36–46 秒通关；人类首次游玩预计 2–4 分钟，但未做真实人类试玩记录。不能宣称“5–8 分钟可玩”。
- **无一键 Windows 导出**：本机没有 `export_presets.cfg` 与 `godot.windows.template_*` 导出模板；G100 是真实游戏进程验收，不是导出包验收。
- **无外部美术/音频**：几何图元与合成音是“可验收下限”，不是商业表现。没有动画骨骼、粒子美术、混音、UI 动效打磨。
- **仅 2D**：3D 原始几何切片未做。
- **自动机器人不等于人类手感**：它能证明可通关、状态正确、无报错，不能证明难度曲线、引导、打击感、重玩价值。
- **奇异变换兜底未被单独覆盖**：G100 夹具在 headless 下主动禁用 content scale，因此没有单独构造“奇异 final transform + `runtime.ui.click`”的回归用例；C++ 兜底路径是防御性实现。

## 7. 离专业下限还差什么

G100 把“能演示”抬到“能通关”。专业游戏开发者的下限还应包含：

1. **5–8 分钟内容**：更多敌人组合、至少两个 Boss 阶段、难度选择；
2. **真实资产管线**：贴图/精灵动画、字体、混音后的音乐与音效、至少一套完整 UI 视觉；
3. **导出与干净机器**：`export_presets.cfg`、Windows 导出模板、在无编辑器机器上双击运行；
4. **人类试玩**：至少 3 名未看过代码的玩家，记录完成率、死亡点、引导卡点与手感反馈；
5. **平台级 QA**：窗口缩放、失焦暂停、手柄、存档损坏、低帧率、长时间运行内存；
6. **可复现打包与版本号**：导出包带版本、变更记录、崩溃日志路径。

这些是 G101 及之后的验收内容，不应算进 G100。
