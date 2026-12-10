# G26 AnimationTree：状态机图编辑

> 状态：**已完成并真机验收**。新增 `animation.tree_graph`（T2，写档）一个高层入口，产品工具从 51 增至 **52 个 / 12 个能力位**。真机 `tests/g26_animation_tree_graph.py` **65 项 0 失败**；同构建 G1/G2/G3/G11/G14–G25 回归全绿。本文记录契约、实现取舍、验收证据与边界。

## 1. 为什么仍是一个工具

G25 的 `animation.tree_query` / `animation.tree` 只覆盖状态机图的读取、参数与 playback 控制；state/transition 的增删改仍需要外部低层工具。v1 也没有对应的 AnimationTree 图编辑入口。

G26 没有按 state/transition 拆成六个工具，而是新增一个 `animation.tree_graph`，用 `action` 区分：

| action | 职责 |
|---|---|
| `state.add` | 新增 `AnimationNodeAnimation` 状态，可带 `animation` 与 `position` |
| `state.remove` | 删除状态；拒绝 `Start` / `End` |
| `state.set` | 改状态位置和/或动画名；只接受 `AnimationNodeAnimation` |
| `transition.add` | 新增 transition，可带模式、条件、淡入、优先级等字段 |
| `transition.remove` | 按 `index` 删除 transition |
| `transition.set` | 按 `index` 改 transition 字段，不换端点 |

这样既保持“少量高层工具”，又让一次图编辑成为**一个 `UndoRedo` action**。

## 2. 契约

### 2.1 参数

```json
{"node": "/root/Main/AnimationTree", "action": "state.add",
 "state": "Jump", "animation": "idle", "position": [500, 100]}
```

```json
{"node": "/root/Main/AnimationTree", "action": "transition.add",
 "from": "Idle", "to": "Jump", "advance_condition": "jump",
 "switch_mode": "sync", "advance_mode": "auto", "xfade_ms": 250,
 "priority": 2, "reset": false, "break_loop_at_end": true}
```

| 参数 | 类型 | 含义 |
|---|---|---|
| `node` | string，必填 | 编辑场景内 `AnimationTree` 的逻辑节点路径 |
| `action` | string，必填 | `state.add` / `state.remove` / `state.set` / `transition.add` / `transition.remove` / `transition.set` |
| `state` | string | `state.*` 必填；`Start` / `End` 为保留节点，任何 state action 都拒绝 |
| `animation` | string | `state.add` / `state.set` 可选；`state.add` 会校验必须是 `AnimationPlayer` 中真实存在的动画名，`state.set` 只写名字 |
| `position` | array | `state.add` / `state.set` 可选；必须 `[x, y]` |
| `from` / `to` | string | `transition.add` 必填；端点状态必须存在 |
| `index` | int | `transition.remove` / `transition.set` 必填；来自 `animation.tree_query` 的 transition `index` |
| `switch_mode` | string | `immediate` / `sync` / `at_end` |
| `advance_mode` | string | `disabled` / `enabled` / `auto` |
| `advance_condition` | string | 条件名；写入 transition 的 `advance_condition` |
| `advance_expression` | string | 表达式文本 |
| `xfade_ms` | int | 淡入毫秒；写入 `xfade_time` 时除以 1000 |
| `priority` | int | transition 优先级 |
| `reset` | bool | transition reset 标志 |
| `break_loop_at_end` | bool | 循环末尾中断标志 |

`xfade_ms` 使用整数是 v2 工具参数层的约束：当前 `ParamType` 没有 `float`。查询仍返回 `xfade_time`（秒，float），因此契约是“写入毫秒、读取秒”。

### 2.2 规则

- `state.add`：重复状态返回 `conflict` + `available`；`Start`/`End` 返回 `invalid_params`；`position` 必须是 `[x,y]`；给了 `animation` 就必须在目标 `AnimationPlayer` 中存在，否则 `not_found` + `available`。
- `state.remove`：不存在返回 `not_found` + `available`；删除状态会同时移除相关 transition。
- `state.set`：至少给 `position` 或 `animation`；状态必须是 `AnimationNodeAnimation`，否则 `invalid_params` + `expected`/`got`。
- `transition.add`：`from`/`to` 必填且必须存在；模式字符串非法返回 `invalid_params`；不显式设置的字段使用 Godot transition 默认值。
- `transition.remove` / `transition.set`：`index` 越界返回 `invalid_params` + `transition_count`；`transition.set` 至少要给一个 transition 字段；不能改 `from`/`to`，换端点需要 remove + add。
- `dry_run`：在状态机副本上完成全部校验与修改，返回 `would_change=true` 和拟议 `state_machine` 快照；不碰真实树、不写 `UndoRedo`、不改 `scene_version`。
- 真实写入：`changed=true`、`state_machine` 快照、`undo_recorded=true`、`undo_seq`、`scene_version`。`scene_version` 必增；action 名是 `Agent: animation.tree_graph`，可被 `editor.undo(agent_only=true)` 识别。

错误码：`invalid_params`、`not_found`、`conflict`、`precondition_failed`、`internal`；`unsupported` 用于非编辑器构建。

## 3. 实现

`engine/modules/agent/animation/animation_tools.cpp` 复用 G25 的 `parse_tree()`、`tree_state_machine_snapshot()`、`clip_names()`、`invalid_params()` 等，新增：

1. `duplicate_tree_state_machine()`：`duplicate(true)` 复制根状态机，所有修改先在副本上完成，避免半改 live 树。
2. `read_tree_vector2()` / `vector2_json()`：只接受 `[x, y]`，不把对象或长度不符的数组静默当 `(0,0)`。
3. `parse_tree_switch_mode()` / `parse_tree_advance_mode()`：把可读字符串收敛为 `AnimationNodeStateMachineTransition` 枚举。
4. `apply_tree_transition_fields()`：只处理 transition 字段；`xfade_ms` 转秒；至少一个字段才置 `any=true`。
5. `tool_animation_tree_graph()`：先校验 action/state/端点/索引，再改副本；`dry_run` 直接返回副本快照；真实写入用 `EditorUndoRedoManager` 的 `set_tree_root`（绑定名，不是 C++ 名 `set_root_animation_node`）+ `set_active` 做单 action 替换，undo 恢复旧根，最后 `tree->advance(0.0)`。

`set_tree_root` 的方法名是本次实测发现的关键点：`AnimationTree` 的绑定名是 `set_tree_root`，C++ 名才是 `set_root_animation_node`；用错名字时 `UndoRedo` 的 method action 不生效，工具会报告成功但 live 树不变。测试已经用“添加后立即可见 + undo/redo + 保存重开”把这条锁住。

## 4. 真机验收

夹具沿用 `tests/fixtures/g25-project`（复制到临时目录）：`Main`、`Sprite2D`、`AnimationPlayer`、`AnimationTree`；根状态机含 `Idle`、`Walk` 与自动 `Start`/`End`，两条 transition，`Idle → Walk` 带 `advance_condition="go"`；`AnimationTree.active=true`。

驱动：`tests/g26_animation_tree_graph.py`。覆盖：

- 初始状态/transition/active；
- `state.add` 的 dry-run：返回拟议状态、真实树不变、`scene_version` 不变；
- `state.add` 真实写入：即时可见、animation/position 正确、active 保持、`scene_version` 增长、`undo_recorded/undo_seq`；
- 重复状态 `conflict`、保留节点 `invalid_params`、缺失动画 `not_found` 且不落树；
- `editor.undo` / `redo` 对新增状态的恢复；
- `state.set` 动画/位置、空字段拒绝、保留节点 `End` 拒绝；夹具没有非动画状态，`state.set` 的非 `AnimationNodeAnimation` 类型分支未单独真机覆盖（代码分支仍保留）；
- `transition.add` dry-run 与真实写入：端点、条件、`switch_mode`、`advance_mode`、`xfade_time`、priority、reset、break_loop_at_end；
- `transition.set` 改模式/条件/淡入，空字段拒绝；非法模式、缺失端点、越界 index 的错误码；
- transition set/add 的 undo/redo；`transition.remove` 与 undo；
- `state.remove` 与 undo，恢复 animation；
- `scene.save` 到临时场景后 `scene.open`，图结构、transition、条件仍存在；
- 缺失节点、非树节点、未知 action。

结果：**65 passed / 0 failed**，日志 `%TEMP%\g26-test-5.out`，VS 2026 Enterprise（MSVC 14.52）+ Windows SDK 10.0.26100 全量重建 `%TEMP%\g26-build-5.log`（20m12s，主程序 `--version` 返回 `4.8.beta.custom_build`）。

同构建回归（build-5）：

| 套件 | 结果 | 日志 |
|---|---|---|
| G1 | 83 PASS / 0 | `%TEMP%\g26-build5-g1.out` |
| G2 | 103 PASS / 0 | `%TEMP%\g26-build5-g2.out` |
| G3 | 187 PASS / 0 | `%TEMP%\g26-build5-g3.out` |
| G11 | 44 PASS / 0 | `%TEMP%\g26-build5-g11_workflow.out` |
| G14 | 66 PASS / 0 | `%TEMP%\g26-build5-g14.out` |
| G15 | 113 PASS / 0 | `%TEMP%\g26-build5-g15.out` |
| G16 | 106 PASS / 0 | `%TEMP%\g26-build5-g16_audio.out` |
| G17 | 112 PASS / 0 | `%TEMP%\g26-build5-g17_material.out` |
| G18 | 31 PASS / 0 | `%TEMP%\g26-build5-g18_logs.out` |
| G19 | 38 PASS / 0 | `%TEMP%\g26-build5-g19_script.out` |
| G20 | 51 PASS / 0 | `%TEMP%\g26-build5-g20_engine.out` |
| G21 | 56 PASS / 0 | `%TEMP%\g26-build5-g21_editor_ui.out` |
| G22 | 33 PASS / 0 | `%TEMP%\g26-build5-g22_animation_playback.out` |
| G23 | 57 PASS / 0 | `%TEMP%\g26-build5-g23_engine_object.out` |
| G24 | 79 PASS / 0 | `%TEMP%\g26-build5-g24_audio_effects.out` |
| G25 | 55 PASS / 0 | `%TEMP%\g26-build5-g25.out` |

G1/G2/G3 工具数断言已同步：G1 默认 54 / 只读 23 / 写档 42 / 危险 54；G3 编辑器写档 41 / 只读 23 / 危险 41；G2 `product_tool_count=52`。

本轮在 VS 2026（MSVC 14.52）上做了全量重建；G26、G1、G2、G3、G11、G14–G25 已在新构建上重跑通过。G4–G10、G12、G13、C6 未在本轮重复跑，仍沿用此前构建的验收结果。

无引擎校验：`python tools/check.py` → `tool-contracts: OK (52 tools, 12 capabilities)`、`python syntax: OK (33 files)`、`checks: OK`。

## 5. 明确不做

- **不递归嵌套/组状态机**：只处理根 `AnimationNodeStateMachine`；嵌套/组状态机图不在 G26 范围。
- **不换 transition 端点**：`transition.set` 只改字段；换 `from`/`to` 需要 remove + add。
- **不做 audio 轨道 key**：动画域仍未覆盖 `audio` 轨道关键帧。
- **不保证播放中编辑的 playback 位置**：根状态机被副本替换，`active` 会保留，但当前状态/进度不承诺原样保持；需要严格保持语义的播放中编辑仍属后续。
- **`state.set` 不校验动画存在性**：它只写 `AnimationNodeAnimation.animation` 名字，允许调用方先建图、后补动画；`state.add` 在提供 `animation` 时会校验并回 `available`。
- **非动画状态类型未真机覆盖**：`state.set` 的 `AnimationNodeAnimation` 类型校验是代码分支；G26 夹具只有 `Idle`/`Walk` 两个动画状态，测试里的 `End` 用例实际命中保留节点校验，没有构造出非动画状态。
- **不做非 primitive 参数**：G25 已限定参数为 bool/int/float/string/StringName；G26 不扩展。
- **不把运行态控制写进撤销栈**：G26 的图编辑是场景内容，写 `UndoRedo`；playback 控制仍由 G25 的 `animation.tree` 负责，不写撤销栈。
