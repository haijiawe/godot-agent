# G39 嵌套 AnimationTree 与非 primitive 参数

> 状态：已完成。真机 `tests/g39_animation_nested.py` 17 项 0 失败（`%TEMP%\g39-test-2.out`）；
> `tests/g39_animation_params.py` 9 项 0 失败（`%TEMP%\g39-test-3.out`）；构建 `%TEMP%\g39b-build2.log`。

## 1. 嵌套状态机

`animation.tree_graph` 新增：

- `machine_path`：斜杠分隔的嵌套状态机路径，默认空（根状态机）；
- `kind`：`animation` / `state_machine` / `blend_tree`，默认 `animation`。

`state.add` 可在父状态机内创建 `AnimationNodeStateMachine` 或 `AnimationNodeBlendTree`。
每次编辑先复制根状态机，再按 `machine_path` 解析目标子状态机，所有 state/transition
操作作用于副本，最后一次 `set_tree_root(after_root)`，一个 undo 覆盖整个根副本。

## 2. 非 primitive 参数

`animation.tree_query` 的 `include_parameters` 从 primitive 扩展到：

- `Vector2`：`[x,y]` 或 `{x,y}`；
- `Vector3`：`[x,y,z]` 或 `{x,y,z}`；
- `Color`：`#rrggbb[aa]` 或 `[r,g,b,a]`；
- `NodePath`：字符串；
- `Array`：最多 1024 项；
- `Dictionary`：最多 256 项。

`animation.tree` 的 `set` 对上述类型做同样的解析与类型校验，写入后回读；
`dry_run` 不改状态。

## 3. 边界

- `machine_path` 只能解析 `AnimationNodeStateMachine`；`AnimationNodeBlendTree` 可作为
  `state.add` 的 `kind` 创建，但不能直接用 `machine_path` 深入编辑其内部节点。
- 每次编辑复制整个根状态机，树很大时有一次性复制成本。
- `Object` 类型参数仍不支持。
- 播放中编辑没有专门处理；编辑期间播放状态由调用方自行决定是否先 stop。
