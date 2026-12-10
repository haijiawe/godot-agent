# G25 AnimationTree：状态机查询与运行时控制

> 状态：**已完成并真机验收**。新增 `animation.tree_query`（T1，只读）与 `animation.tree`（T2，写档）两个高层工具，产品工具从 49 增至 **51 个 / 12 个能力位**。真机 `tests/g25_animation_tree.py` **55 项 0 失败**；同构建 G1/G2/G3/G11/G14/G15/G16/G17/G18/G19/G20/G21/G22/G23/G24 回归全绿。本文记录契约、实现取舍、验收证据与边界。

## 1. 为什么是两个工具

G14 的 `animation.query/mutate` 与 G22 的 `animation.playback` 都只覆盖 `AnimationPlayer`。`AnimationTree` 是另一套对象模型：根节点是 `AnimationRootNode`，状态机状态、transition、参数和 `AnimationNodeStateMachinePlayback` 都不在 `AnimationPlayer` 的动画库里。v1 也没有直接对应的 AnimationTree 高层入口。

因此 G25 不按 state/transition 拆成多个低层动作，而是增加两个入口：

| 入口 | 职责 |
|---|---|
| `animation.tree_query` | 一次读出树配置、状态机图、当前 playback 与可选参数 |
| `animation.tree` | 一个 `action` 入口覆盖 `set` 参数/开关与 `start/travel/next/stop` 控制 |

## 2. 契约

### 2.1 `animation.tree_query`

```json
{"node": "/root/Main/AnimationTree", "include_parameters": true}
```

`node` 是编辑场景内的逻辑节点路径，必须是 `AnimationTree`。返回：

| 字段 | 含义 |
|---|---|
| `node` | 逻辑路径 |
| `active` | `AnimationTree.active` |
| `root_type` | 根 `AnimationRootNode` 的类名；为空表示没有根 |
| `animation_player` | `AnimationTree.animation_player` 的 `NodePath` |
| `advance_expression_base_node` | 同名字段 |
| `state_machine` | 仅当根是 `AnimationNodeStateMachine` 时返回 |
| `playback` | 仅状态机根时返回当前 playback |
| `parameters_included` | 是否请求参数 |
| `parameters` / `parameter_count` / `parameters_truncated` | `include_parameters=true` 时返回 |

`state_machine`：

| 字段 | 含义 |
|---|---|
| `states` | 每项含 `name`、`type`、`caption`、`position`；`AnimationNodeAnimation` 额外含 `animation` |
| `state_count` / `states_truncated` | 已返回状态数与 128 上限截断标记 |
| `transitions` | 每项含 `index`、`from`、`to`、`switch_mode`、`advance_mode`、`advance_condition`、`advance_expression`、`xfade_time`、`priority`、`reset`、`break_loop_at_end` |
| `transition_count` / `transitions_truncated` | 真实 transition 总数与 256 上限截断标记 |
| `state_machine_type` | `root` / `nested` / `grouped` |
| `allow_transition_to_self` / `reset_ends` / `graph_offset` | 状态机自身设置 |

`playback`：`current`、`playing`、`is_end`、`fading_from`、`current_position`、`current_length`、`fading_from_position`、`fading_from_length`、`fading_time`、`fading_pos`、`travel_path`。

`parameters` 只返回可写的 `bool` / `int` / `float` / `string` / `StringName` 属性，最多 128 项；`resource_*`、`script`、`playback` 等只读/对象属性不返回。状态机条件参数的实际名称是 `parameters/conditions/<name>`，例如夹具中的 `parameters/conditions/go`。

### 2.2 `animation.tree`

```json
{"node": "/root/Main/AnimationTree", "action": "set", "active": true,
 "parameters": {"go": true}}
```

```json
{"node": "/root/Main/AnimationTree", "action": "travel", "state": "Walk",
 "reset_on_teleport": true}
```

| 参数 | 含义 |
|---|---|
| `node` | 必填，逻辑节点路径 |
| `action` | `set`（默认）/ `start` / `travel` / `next` / `stop` |
| `active` | 仅 `set`，设置 `AnimationTree.active` |
| `parameters` | 仅 `set`，非空对象；键可以是完整 `parameters/...`，也可以在唯一匹配时使用 `conditions/go` 或 `go` 这类短名 |
| `state` | `start` / `travel` 必填，目标状态名 |
| `reset` | `start` 是否重置，默认 true |
| `reset_on_teleport` | `travel` 是否在传送时重置，默认 true |

规则：

- `set` 至少要给 `active` 或 `parameters` 之一；两者可以同时给。
- 参数按目标 `PropertyInfo` 校验类型：bool 只收 bool；int 收整数并检查 INT32 范围；float 收数字；string 最长 256 字符；带 `PROPERTY_HINT_RANGE` 时检查 `min,max`，`or_less` / `or_greater` 不强制边界。
- 参数写入后逐项回读；任一项失败会把已写项恢复为旧值并回 `internal` + `rolled_back=true`。`active` 写入失败同样回滚参数和 active。
- `start` / `travel` 要求树 `active=true`，否则 `precondition_failed`，并提示先用 `action=set, active=true`。目标状态必须存在，否则 `not_found` + `available`。
- `start/travel/next/stop` 调用 `AnimationNodeStateMachinePlayback` 后立即 `tree->advance(0.0)`，因此同一个响应里的 `playback.current` 已经是新状态；这不是让动画真正播放一帧，而是让状态机完成当前切换。
- `dry_run` 返回 `would_set` / `would_start` / `would_travel` / `would_next` / `would_stop`，不写参数、不改 `active`、不调用 playback。
- 运行态控制不写 `UndoRedo`，`undo_recorded=false`，不改 `scene_version`。这是编辑器预览状态，不是场景/资源内容。

错误码：`invalid_params`、`not_found`、`precondition_failed`、`internal`；`unsupported` 用于非编辑器构建。

## 3. 实现

`engine/modules/agent/animation/animation_tools.cpp` 复用既有 `json_safe`、`node_logical_path`、`resolve_scene_node`、`invalid_params`、`read_number` 等工具函数，新增：

1. `parse_tree()`：校验编辑器进程、edited scene、逻辑路径与 `AnimationTree` 类型；不通过返回带 `path` / `expected` / `got` 的失败。
2. `tree_state_machine()` / `tree_playback()`：只接受根 `AnimationRootNode` 为 `AnimationNodeStateMachine` 的树；嵌套/组状态机不递归。
3. `tree_state_machine_snapshot()` / `tree_playback_snapshot()`：状态、transition、playback 的只读快照；状态最多 128、transition 最多 256。
4. `is_tree_parameter()` / `find_tree_parameter()` / `validate_tree_parameter()`：参数白名单、短名唯一解析、类型/范围收敛；`playback` 等只读对象不会被误当参数。
5. `tool_animation_tree()`：先完整校验参数，再写真实树；逐项回读，失败回滚；控制动作要求 active，执行后 `advance(0.0)`。

没有引入新依赖，也没有把 AnimationTree 逻辑放进 `scene` 或控制面。工具仍由 `specs/tools/animation.toml` 生成注册表。

## 4. 真机验收

夹具：`tests/fixtures/g25-project`，复制到临时目录后运行；`g25_tree.tscn` 含 `Main`、`Sprite2D`、`AnimationPlayer`、`AnimationTree`：

- `AnimationTree.tree_root` 是 `AnimationNodeStateMachine`，`anim_player="../AnimationPlayer"`，`active=true`；
- 状态 `Idle`、`Walk`（以及自动的 `Start`/`End`）；
- 两条 transition，`Idle → Walk` 带 `advance_condition="go"`。

驱动：`tests/g25_animation_tree.py`。覆盖：

- 查询节点、`active`、`root_type`、状态/动画名、`Start/End`、transition 条件与 `switch_mode`、初始 playback；
- 参数默认省略、`include_parameters=true`、条件参数名、计数与截断标记；
- 缺失节点、非树节点、`set` 空字段、未知 action、错误 active 类型；
- 停用/重新启用、停用后控制拒绝、`scene_version` 不变；
- `set` 的 dry-run、短名 `go`、完整名、未知参数、只读 `playback`、错误类型；
- 未知状态、`start` dry-run 与真实 `Start → Idle`、`travel` dry-run 与真实 `Idle → Walk`、`next`、`stop`；
- 两次 `scene_version` 断言确认控制不写场景版本。

结果：**55 passed / 0 failed**，日志 `%TEMP%\g25-test-2.out`，构建 `%TEMP%\g25-build-2.log`（`BUILD_EXIT=0`）。

同构建回归：

| 套件 | 结果 | 日志 |
|---|---|---|
| G1 | 83 PASS / 0 | `%TEMP%\g25-g1_smoke.out` |
| G2 | 103 PASS / 0 | `%TEMP%\g25-g2_smoke.out` |
| G3 | 187 PASS / 0 | `%TEMP%\g25-g3_smoke.out` |
| G11 | 44 PASS / 0 | `%TEMP%\g25-g11_workflow.out` |
| G14 | 66 PASS / 0 | `%TEMP%\g25-g14_animation.out` |
| G15 | 113 PASS / 0 | `%TEMP%\g25-g15_tilemap.out` |
| G16 | 106 PASS / 0 | `%TEMP%\g25-g16_audio.out` |
| G17 | 112 PASS / 0 | `%TEMP%\g25-g17_material.out` |
| G18 | 31 PASS / 0 | `%TEMP%\g25-g18_logs.out` |
| G19 | 38 PASS / 0 | `%TEMP%\g25-g19_script.out` |
| G20 | 51 PASS / 0 | `%TEMP%\g25-g20_engine.out` |
| G21 | 56 PASS / 0 | `%TEMP%\g25-g21_editor_ui.out` |
| G22 | 33 PASS / 0 | `%TEMP%\g25-g22_animation_playback.out` |
| G23 | 57 PASS / 0 | `%TEMP%\g25-g23_engine_object.out` |
| G24 | 79 PASS / 0 | `%TEMP%\g25-g24_audio_effects.out` |

G1/G2/G3 的工具数断言曾按 G25 时工具面更新（G25 时：G1 默认 53 / 只读 23 / 写档 41 / 危险 53；G3 编辑器写档 40 / 只读 23 / 危险 40；G2 `product_tool_count=51`）；G32 后当前为 54。

无引擎校验：`python tools/check.py` → `tool-contracts: OK (51 tools, 12 capabilities)`、`python syntax: OK (32 files)`、`checks: OK`。

## 5. 明确不做

- **G25 不做图编辑**：G25 只读图、改参数/active、控制 playback；state/transition 的 add/remove/set 已由 **G26** 的 `animation.tree_graph` 补齐（见 `docs/31`）。
- **不递归嵌套状态机**：只处理根 `AnimationNodeStateMachine`；嵌套/组状态机、BlendTree 的图结构不在 G25 范围。
- **不覆盖非 primitive 参数**：Vector2/Color/Object 等参数不出现在 `parameters`，也不接受写入；需要时走 `engine.object` 或后续专用入口。
- **不做 audio 轨道 key、播放中编辑保持**：仍是动画域剩余缺口。
- **不把运行态控制写进撤销栈**：`AnimationTree` 控制是预览状态，`scene_version` 与 `UndoRedo` 都不变；可撤销的内容编辑仍走 `animation.mutate`。
