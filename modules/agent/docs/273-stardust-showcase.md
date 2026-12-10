# 273 — G278 中文可玩展示版：星尘收集者

> 回答 G276 截图“为什么是英文、质量怎么这么低”：G276 的提示词把
> `MINI COIN RUN` / `Coins: 0` / `YOU WIN!` 写死了，且只要求 `ColorRect`，
> 所以它本来就是一个英文、纯色块的**最小验收探针**，不是游戏展示版。
> G278 是重新做的中文可玩切片：本地 SVG 美术、中文 UI、5 枚星币、粒子、
> 胜利面板和重开，并用真实游戏进程做验收。

## 结果

- `G278_RESULT=PASS`，`G278_CHECKS=12`
- `playtest.run` 真实启动游戏，`completed_steps=13`，`failed_step=-1`
- 独立状态：`星币 1 / 5` → `星币 5 / 5`，`won=true`
- 三张真机截图：开始、收集 1 枚、胜利

![开始画面](evidence/g278/g278-stardust-start.png)

![收集一枚](evidence/g278/g278-stardust-one.png)

![胜利](evidence/g278/g278-stardust-win.png)

## 做了什么

- `main.tscn`：960×540；夜空背景、月亮、5 枚星币、小宇航员、HUD、胜利卡片。
- `art/background.svg`：深蓝到紫色渐变、星点、月亮光晕、远山、暗角。
- `art/player.svg`：带喷气背包、围巾、发光头盔的小宇航员。
- `art/coin.svg`：金色星币，带内外高光和光晕。
- `scripts/main.gd`：方向键移动、距离收集、HUD 中文化、胜利/`R` 重开、
  `stardust_state` / `stardust_collect` / `stardust_reset` 命令。
- `scripts/effects.gd`：代码绘制的拖尾、爆裂光环，不依赖粒子材质或贴图。
- `addons/g278_probe`：编辑器探针，`playtest.run` 启动真实游戏进程，按步骤
  收集 5 枚星币并核对中文 HUD、`won` 和截图。

## 和 G276 的关系

G276 仍然是**真实模型最小生成验收**：证明模型能写 `main.tscn` + `main.gd`
并通过 `playtest.run`。G278 是**展示层重做**，不冒充模型自主产物；
它用同一套 AgentHost / playtest / 截图链路验证“中文 + 好看”的目标。

## 复现

```powershell
D:\Dev\Python315\python.exe tests\g278_stardust.py --timeout 120
```

也可以直接用 Godot 4.8 打开
[`tests/fixtures/g278-stardust-collector/`](../tests/fixtures/g278-stardust-collector/)，
按 F5 试玩；方向键移动，`R` 重开。

## 边界

- 仍是 2D 切片：没有关卡编辑、存档、音效、移动端适配。
- 中文依赖 `SystemFont` 的微软雅黑 / Noto Sans CJK；没有 CJK 字体的机器会回退。
- 探针用 `stardust_collect` 命令做确定性验收；方向键移动已实现，但尚未用
  `playtest.run` 的 `input` 步骤做按键位移断言。
