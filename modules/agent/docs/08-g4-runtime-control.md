# G4 游戏控制验收

目标：在真游戏进程里提供输入、时间、步进、日志和命令桥；编辑器侧四个工具经同一
endpoint 转发，不阻塞游戏主循环。

## 工具

| 工具 | 参数 | 行为 |
|---|---|---|
| `runtime.input` | `run_id` / `action` / `pressed` / `strength_percent` | 只接受 `InputMap` 已注册的 action；未知 action 返回 `not_found` + `available[]`；按下/释放成对记录 |
| `runtime.time` | `run_id` / `scale_percent` 0–1000 / `freeze` | `Engine::set_time_scale(percent/100.0)` + `set_freeze_time_scale`；返回 `time_scale/effective_time_scale/frozen` |
| `runtime.step` | `run_id` / `frames` 1–300 / `timeout_ms` | 端点只登记 `target_frame` 并立即返回；编辑器侧轮询 `runtime.state` 到目标帧，超时返回 `timeout`，进程退出返回 `not_running` |
| `runtime.command` | `run_id` / `command` / `args` | 只调用游戏显式 `AgentHost.register_command(name, schema, callable)` 的命令；未注册返回 `not_found` + `available[]`，不做反射 |

四个工具均为 `T3` / `runtime.control`，在危险档可见。

## 端点

`GameEndpoint` 新增：

- `runtime.state`：frame / physics_frame / game elapsed / wall elapsed / time_scale / frozen / pressed_actions / commands / step_pending；
- `runtime.input`、`runtime.time`、`runtime.step`、`runtime.command`、`runtime.release_all`。

`elapsed_ms` 是累计的**游戏时间**（每帧 wall delta × effective_time_scale），冻结后
不再增长；`wall_elapsed_ms` 单独给出，用于区分“引擎冻结”和“进程无响应”。
停止/退出前统一 `release_all`，避免按下的 action 留在引擎里。

## 命令桥

GDScript 侧：

```gdscript
Engine.get_singleton("AgentHost").register_command(
    "set_score", {"args": {"value": "int"}}, Callable(self, "_set_score"))
```

schema 支持 `{"args": {...}}` 或直接 `{arg: type}`，类型为
`String/int/bool/float/Array/Dictionary`；可选顶层 `required` 数组。Godot 的 JSON
解析把数字变成 FLOAT，因此 `int` 接受**整数值的 FLOAT**；`float` 同时接受 INT。
未注册命令、未知参数、类型不符分别返回 `not_found` / `invalid_params`，并带
`available[]` 或 `param/expected`。

## 验收

游戏端点（无 `--editor`，真进程 + socket）：

```powershell
python tests/g4_smoke.py --keep
```

22 项 PASS：ready、命令注册、未知 action、按下/释放、10 帧步进、游戏循环收到
输入、冻结时游戏时间不变而 frame 增长、解冻恢复、`set_score` / `echo`、未注册
命令、类型错误、未知参数、`quit` 干净退出。

编辑器全链路（`--editor --headless --agent-allow-danger`，GDScript 探针）：

```powershell
python tests/g4_smoke.py --editor --keep
```

15 项 PASS：`runtime.run start` → `runtime.run query` 到 ready → 四个控制工具 →
`runtime.run query stop`。

## 回归

- C6 游戏进程三档：只读 7 / 写 10 / 危险 17，`3/3` 通过；
- G1：83 项，`0` 失败；
- G2：103 项，`0` 失败；
- 工具契约：22 tools / 12 capabilities，`tools/gen-tool-specs.py --check` 与
  `tools/check.py` 全绿。

## G85 扩展：SceneTree 控制

`runtime.scene`（T3、`runtime.control`）补上运行中场景管理：`state` 回读当前场景路径/名称、
`paused`、根子节点数与帧号；`pause`/`resume` 设置 `SceneTree` 暂停；`change` 加载存在的
`res://` `.tscn`/`.scn`；`reload` 重载当前场景。切场景/重载在帧末生效，测试用 `state` 轮询
`scene_path`。G4 直接端点扩到 37 项，G66 工具层扩到 26 项，均 0 失败。
