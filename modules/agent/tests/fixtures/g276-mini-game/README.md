# G276 最小可玩 2D 收集游戏

这是 `tests/real_model_e2e.py --game` 的真实模型产物，不是手写夹具：

- 模型：本地网关 `auto/deepseek-v4.1-flash`
- 生成方式：模型一次 `workspace.apply_patch` 新建 `mini_game/main.tscn` 与 `mini_game/main.gd`
- 验收方式：探针应用审核层暂存文件，重新从磁盘加载场景，再用 `playtest.run` 启动真实游戏进程
  - `mini_collect` 后断言 `coins=1`、`hud=Coins: 1`、`coin_alive=false`
  - 同时截图 `user://agent/shots/g276-game.png`

## 运行

用 Godot 4.8 打开本目录，按 F5；或：

```powershell
D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe --path .
```

方向键移动青色方块，碰到金色方块即收集，HUD 与标题更新。
