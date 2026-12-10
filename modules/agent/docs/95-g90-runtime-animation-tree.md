# G90：运行中 AnimationTree 参数与状态机控制

> 状态：**已完成**。工具面仍 **113 个产品工具 / 12 个能力位（T1 38 / T2 49 / T3 26）**；
> 本轮不新增工具，把 `runtime.animation` 从只控制 `AnimationPlayer` 扩到
> `AnimationTree`：`tree_state` 只读快照，`tree_set` 写参数/active，
> `tree_start/tree_travel/tree_next/tree_stop` 控制根状态机。
> 真机 `tests/g90_runtime_animation_tree.py` 32/0，G89 29/0 回归通过。

## 1. 为什么补这一块

G89 只覆盖 `AnimationPlayer`，游戏里的 `AnimationTree` 仍要靠
`runtime.object` 逐项 `get/set/call`，或者让游戏自己注册命令：

- 没有统一快照：不知道树是否 active、根节点类型、有哪些状态、当前播放到哪；
- 没有参数校验：`parameters/*` 是 `Object` 动态属性，写错名字/类型只会在游戏里静默失败；
- 没有确认门：改运行中树参数和 `travel()` 与改 `AnimationPlayer` 一样，应该走 T3 确认；
- 没有 dry-run：agent 无法先验证参数名、状态名和值类型。

G90 按 v2 的“语义工具 + 通用导轨 + 窄口”处理：扩展现有 `runtime.animation`，
不新增第 114 个工具，也不恢复 v1 的低层 `animation.tree_*` 面。

## 2. 契约

`specs/tools/runtime.toml` 的 `runtime.animation`：

| 项 | 值 |
|---|---|
| capability | `runtime.control` |
| requires | `runtime.read` |
| tier | `T3` |
| thread | `main` |
| dry_run | `true` |
| editor_only | `true` |

`action` 增加：

| action | 语义 |
|---|---|
| `tree_state` | 从 `/root` 递归收集 `AnimationTree`，返回 active、根类型、状态列表、播放快照和可写参数；**不需要确认** |
| `tree_set` | 按 `parameters`（对象）批量写 `parameters/*`，可选 `active`；先全量校验再应用，写入后逐项回读，不匹配回滚 |
| `tree_start` | 根状态机 `playback.start(state, reset)`，要求 `active=true` |
| `tree_travel` | 根状态机 `playback.travel(state, reset_on_teleport)`，要求 `active=true` |
| `tree_next` | 根状态机 `playback.next()` |
| `tree_stop` | 根状态机 `playback.stop()` |

新增参数：

- `tree`：`AnimationTree` 的逻辑路径，如 `/root/G89Game/Tree`；
- `parameters`：`{ "Blend2/blend_amount": 0.75 }` 或完整
  `parameters/Blend2/blend_amount`；名称可短写，但必须唯一；
- `active`：`tree_set` 可单独或与 `parameters` 一起设置；
- `state`：`tree_start/tree_travel` 的目标状态；
- `reset`、`reset_on_teleport`：默认 `true`。

`tree_state` 与 `state` 一样只读；其余 `tree_*` 在非 dry-run 时必须 `confirm`。
`runtime_tool.cpp` 的确认门只对写 action 生效，`tree_state` 不要求确认。

## 3. 返回形状

`tree_state`：

```json
{
  "trees": [
    {
      "path": "/root/G89Game/Tree",
      "name": "Tree",
      "class": "AnimationTree",
      "active": true,
      "animation_player": "../Anim",
      "root_type": "AnimationNodeStateMachine",
      "states": ["Idle", "Move"],
      "state_count": 2,
      "transition_count": 2,
      "state_machine_type": "root",
      "playback": {
        "current": "Idle",
        "playing": true,
        "is_end": false,
        "current_position": 0.0,
        "current_length": 1.0,
        "travel_path": []
      },
      "parameters": {
        "parameters/Blend2/blend_amount": 0.5
      },
      "parameter_count": 1,
      "parameters_truncated": false
    }
  ],
  "tree_count": 1,
  "scanned_nodes": 7
}
```

`tree_set` 返回 `before` / `after` 两棵树快照，以及 `changed/applied`；
`tree_start/tree_travel/tree_next/tree_stop` 返回 `current_before`、`after` 和
对应的 `started/traveled/stepped/stopped`。写操作不进入 `UndoRedo`，不改
`scene_version`——运行期状态不是场景编辑。

## 4. 实现位置

| 文件 | 变化 |
|---|---|
| `specs/tools/runtime.toml` | 扩展 `runtime.animation` 的 action 与参数 |
| `engine/modules/agent/register_tools.cpp` | 生成器重写，仍 113 工具 |
| `engine/modules/agent/runtime/runtime_tool.cpp` | `tree_state` 免确认，其余 tree 写 action 走确认门 |
| `engine/modules/agent/runtime/runtime_manager.cpp` | action 白名单、`tree/parameters/active/state/reset` 收敛、`_control` 转发 |
| `engine/modules/agent/runtime/runtime_server.{h,cpp}` | `_handle_animation_tree()`、树快照、参数查找/类型转换/回读回滚、状态机 playback 控制 |
| `tests/fixtures/g89-project/g89_game.gd` | 增加 `Tree`（状态机）与 `ParamTree`（BlendTree），并让 `g89_state` 回报树状态 |
| `tests/g90_runtime_animation_tree.py` | 新建，32/0 |

运行时只依赖 `AnimationTree`、`AnimationNodeStateMachine` 和
`resource_value::coerce`，不引入 editor-only 头文件，也不新增第三方依赖。

## 5. 构建与验收

| 项 | 结果 |
|---|---|
| 编辑器构建 | `%TEMP%\g90-build-1.log` EXIT=0，25.58s |
| `template_debug` 构建 | `%TEMP%\g90-template-1.log` EXIT=0，21.45s；产物 80,144,384 bytes |
| G90 真机 | `tests/g90_runtime_animation_tree.py` **32/0**（`%TEMP%\g90-test-1.log`） |
| G89 回归 | 29/0（`%TEMP%\g90-g89-regress.log`） |
| `tools/check.py` | **113 tools / 12 capabilities / 100 Python files**，OK |

G90 覆盖：两棵树快照、active/root_type/states/playback、BlendTree 参数名发现、
`tree_set` dry-run/确认门/active 写入与回读、inactive 树拒绝控制、`tree_start`
dry-run/确认门/落到 Idle、`tree_travel` 到 Move、`tree_next`、`tree_stop`、
参数 dry-run/确认门/0.75 回读、未知参数 `not_found`、非树节点 `invalid_params`。

## 6. 边界

- 只控制**根状态机**；嵌套状态机的 `machine_path` 不在本轮，仍可用
  `runtime.object` 或游戏命令。编辑器侧 `animation.tree_graph` 支持嵌套图编辑，二者不混用。
- 不做 `AnimationTree` 任意方法透传；只暴露 active、parameters 和根状态机四个 playback 动作。
- `tree_set` 的参数值走 `resource_value::coerce`，支持 bool/int/float/string/
  NodePath/Vector2/Vector3/Color/Array/Dictionary；Object 仍按资源句柄规则处理。
- 运行期修改不持久化、不进 `UndoRedo`；游戏重启后回到 `.tscn`/`.tres` 里的初始状态。
- `tree_state` 每棵树最多列 128 个参数，扫描上限 64 棵树 / 4096 个节点。
