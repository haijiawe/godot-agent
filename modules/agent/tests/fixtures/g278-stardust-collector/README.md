# G278 星尘收集者

这是对 G276“英文 + 纯色块”最小切片的展示版回答：**中文 UI、SVG 美术、五个星币、收集粒子、胜利面板和重开**。

## 玩

- 用 Godot 4.8 打开本目录，按 F5。
- 方向键移动小宇航员，碰到星币即收集。
- 收集 5 枚后出现“收集完成！”，按 `R` 再来一次。

## 结构

- `main.tscn`：960×540 场景，背景、5 个星币、玩家、UI、胜利面板。
- `scripts/main.gd`：移动、碰撞、HUD、胜利/重开、`stardust_state` / `stardust_collect` / `stardust_reset` 命令。
- `scripts/effects.gd`：代码绘制的拖尾、收集爆裂和光环，不依赖粒子材质或外部贴图。
- `art/*.svg`：本地 SVG 背景、宇航员、星币；Godot 首次打开时导入。
- `addons/g278_probe`：真机验收探针，`playtest.run` 启动游戏进程，检查中文 HUD 和 5 次收集/胜利状态。

## 验收

```powershell
D:\Dev\Python315\python.exe tests\g278_stardust.py --timeout 120
```

探针输出：

- `G278_RESULT=PASS`，`G278_CHECKS=12`
- `completed_steps=13`，`failed_step=-1`
- `one_hud=星币 1 / 5`，`win_hud=星币 5 / 5`，`won=true`
- 截图：`docs/evidence/g278/g278-stardust-start.png`、`...-one.png`、`...-win.png`

## 边界

- 这是展示切片，不是完整商业游戏：没有关卡编辑、存档、音效和移动端适配。
- UI 字体用 `SystemFont` 优先取微软雅黑 / Noto Sans CJK；换到没有这些字体的机器上会回退，中文可能变字。
- 玩法用命令做确定性验收；方向键移动已实现，但探针当前用 `stardust_collect` 直接触发收集，未做按键位移断言。
