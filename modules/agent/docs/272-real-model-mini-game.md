# 272 — G276 真实模型最小可玩 2D 游戏

> 从“生成一个方块场景”推进到“让真实模型写出一个能启动、能收集、能判定胜负的游戏”。
> 这是产品能力验收，不是游戏美术交付；画面是刻意最小的纯色块切片。

## 结论

`tests/real_model_e2e.py --headful --game` 在真实网关
`auto/deepseek-v4.1-flash` 上通过：

- `REAL_RESULT=PASS`，`REAL_FAILURES=0`
- 游戏判据 **17/17**，原有 7 个基础用例继续 PASS
- 模型只调用 **2 次工具**：一次 `workspace.apply_patch` 写两个文件，然后给出最终总结
- 真实游戏进程 `playtest.run` 完成 4 步，`failed_step=-1`
- `mini_collect` 后独立回读：`coins=1`、`hud="Coins: 1"`、`coin_alive=false`
- 游戏窗口截图已产出，见 [`evidence/g276/g276-generated-game.png`](evidence/g276/g276-generated-game.png)

## 模型产物

模型一次 patch 创建：

- `res://mini_game/main.tscn`
  - `Main`（Node2D，挂 `main.gd`）
  - `Background`（ColorRect，640×360，深蓝）
  - `Title`（Label，`MINI COIN RUN`）
  - `Player`（ColorRect，32×32，青色）
  - `Coin`（ColorRect，24×24，金色）
  - `HUD`（Label，初始 `Coins: 0`）
- `res://mini_game/main.gd`
  - `_process` 用 `Input.get_vector("ui_left", "ui_right", "ui_up", "ui_down")` 移动并夹在 640×360 内
  - 玩家中心与金币中心距离 < 30 时收集：金币隐藏、`coins += 1`、HUD 更新、标题改 `YOU WIN!`
  - `_ready` 通过 `Engine.get_singleton("AgentHost")` 注册 `mini_collect` / `mini_state`
  - `MINI_READY` 作为 `playtest.run` 的启动标记

模型没有复用 G269 的 GDScript；G269 只是验收协议参考。两个文件保存在
[`tests/fixtures/g276-mini-game/`](../tests/fixtures/g276-mini-game/)，
可直接用 Godot 4.8 打开按 F5 试玩（方向键移动）。

## 验收链路

1. 探针配置模型，`llm_configure({"max_steps": 16, "max_tokens": 8000})`。
2. 模型用一次 `workspace.apply_patch` 提交两个新文件；确认门由探针自动批准。
3. `llm_keep_writes()` 把审核层暂存文件落盘。
4. 探针用 `ResourceLoader.CACHE_MODE_IGNORE` 从磁盘重新加载：
   - `main.tscn` 根是 `Main` 且挂了脚本
   - `Player` / `Coin` 是 `ColorRect`，`HUD` 是 `Label`
   - `main.gd` 包含 `mini_collect`、`mini_state`、`get_vector`
5. `EditorInterface.open_scene_from_path()` 打开游戏场景。
6. `playtest.run` 启动真实游戏进程，`ready_marker=MINI_READY`，步骤：
   - `wait` 4 帧
   - `command mini_collect`
   - `capture` 到 `user://agent/shots/g276-game.png`
   - `command mini_state`，`expect={"coins":1,"hud":"Coins: 1","coin_alive":false}`
7. 探针读回 `completed_steps=4`、`failed_step=-1`，再从最后一步 `data.value` 逐项断言，
   不采信模型文字。

## 过程中修的两个测试问题

- **2400 token 上限不够写 diff**：第一次运行 `finish_reason=length`、
  `completion_tokens=2400`、`tool_call_count=0`，模型还没开始调用工具就被截断。
  `--game` 分支单独把 `max_tokens` 提到 8000，其他用例仍用 2400。
- **`max_steps` 太紧导致写完文件但没总结**：第二次运行游戏逻辑已全部通过，
  但模型在 12 步内做完 patch 后继续回读文件，没来得及输出最终文本。
  提到 16 步，并在提示中明确“apply_patch 成功后立即停止”；
  同时把 `game_done` 从只看 `phase=done` 收紧为 `done:stop`，
  避免把 `max_steps` 冒充正常完成。
- `GDScript.can_instantiate()` 对已注册的脚本资源返回 false，不是脚本坏；
  测试改为只判非空，脚本能否真正运行由 `playtest.run` 证明。

## 复现

```powershell
$env:REAL_MODEL_API_KEY = "<本机网关 key>"
D:\Dev\Python315\python.exe tests\real_model_e2e.py `
  --endpoint http://127.0.0.1:3425/v1 `
  --model auto/deepseek-v4.1-flash `
  --headful --game --keep --timeout 1200
```

`--game` 需要 `--headful`，并会为探针追加 `--agent-allow-danger`：
`playtest.run` 是 `runtime.control` / T3，写档看不到它。
模型工具面因此是 122 个，但提示词只要求它写两个文件；
最终运行实际只用了 2 次工具调用。

## 边界

- 这是最小可玩切片，不是完整游戏：纯 `ColorRect`、无贴图、无音频、无动画、无存档。
- 英文 `MINI COIN RUN` / `Coins: 1` / `YOU WIN!` 是提示词写死的，目的是让最小验收的字符串断言稳定；它不是模型不会中文。中文、SVG 美术和五个星币的展示版见 [273-stardust-showcase.md](273-stardust-showcase.md)。
- `playtest.run` 验证的是命令驱动的收集状态；脚本里的方向键移动已实现，但本轮没有
  用 `input` 步骤做按键位移断言。
- 2D 观感仍是最小演示；如果要做“好看的”2D，需要资产/主题/布局层，不是本轮验收目标。
- 真实模型输出不保证每次一致；本记录的是本机网关一次通过的结果。
