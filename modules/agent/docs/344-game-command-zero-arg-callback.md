# 344 — 无参游戏命令回调返回空字典的根因修复

## 现象

G291 真实模型跑完打砖块工程后，外部验收出现 9/14：

- 场景能打开、截图非空、资源已导入；
- `playtest.run` 成功，`playtest_state` 命令步骤也显示 `ok=true`；
- 但 `paddle_moves_right`、`ball_moves`、`bricks_in_range`、`score_matches_bricks`、`state_playing` 全挂，取值详情是 `[None, None]` 或 `None`。

## 根因

模型按题面要求把命令注册成无参 lambda：

```gdscript
host.register_command("playtest_state", {}, func() -> Dictionary:
    return {"score": score, "bricks_left": bricks_left, ...}
)
```

而 `AgentHost::call_game_command()` 之前固定调用 `command->handler.call(p_args)`，即使 `p_args` 是空字典也塞一个参数给回调。GDScript 对无参回调收到多余参数后报调用错误并返回 `Dictionary` 类型默认值 `{}`。因此命令看起来“已注册、调用成功”，实际没用字段。

## 修复

`modules/agent/agent_host.cpp`：

- 回调声明参数个数为 0 时调用 `handler.call()`；
- 其余回调保持原样调用 `handler.call(p_args)`，兼容 `g269_team_task` 这类 `func _cmd_state(_args: Dictionary)` 写法。

## 验证

1. 新增确定性探针 `tests/g333_command_arity.py`，同时注册无参 lambda 和带 `Dictionary` 参数的方法，经 `playtest.run` 调用断言返回值。结果：
   `RUN_PASS=g333_command_arity 3.9s`。
2. 对修复前真实模型产出的保留工程 `g291-live-keep` 做外部复验：
   `VERIFY passed=14 total=14`，`G291_VERIFY=PASS`，详见 `docs/evidence/g291/verify-fixed-14of14.txt`。
3. 重建 `editor`、`template_debug`、`template_release` 三套目标成功；`g81_export_agent` 回归 `RUN_PASS 4.1s`。

## 未完成的长跑复跑

完整 G291/G296 真实模型复跑在收尾时被本机网关外部配额阻断，不是探针失败：

- `trae-cn/deepseek-v4.1-flash-max`：`HTTP 429`，`Trae CN: Your requests have exceeded the quota`；
- `auto/deepseek-v4.1-flash`：`HTTP 401`，WorkBuddy refresh token revoked；
- `opencode-zen-free/deepseek-v4.1-flash-free`：跑到第 26 步被上游 `HTTP 400 InvalidParameter` 中断；
- `opencode-zen-free/mimo-v2.6-flash-free`：模型过慢，900s 回合超时。

待网关配额/登录恢复后，继续按单进程顺序执行：

```powershell
cd D:\godot-master\godot-master\modules\agent
python tests\run_all.py --manual --filter 'g291_agent_game' -j 1 --timeout 1200 --exe 'D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe'
python tests\run_all.py --manual --filter 'g296_team_game' -j 1 --timeout 2700 --exe 'D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe'
```