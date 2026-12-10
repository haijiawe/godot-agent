# G30/G31 动画过渡端点与 TileMap 随机填充

> 目标：继续补 v1/v2 缺口，不新增工具，保持高层工具面。
> 结论：G30 让 `animation.tree_graph transition.set` 支持换 `from`/`to` 端点；G31 给 `tilemap.mutate` 增加 `cells.random_fill`。真机 G30 26/0、G31 35/0。

## 1. G30：AnimationTree 过渡端点

`transition.set` 原来只能改模式/条件/淡入等字段，换端点要 remove + add，会丢索引位置。现在支持可选 `from` / `to`：

| 字段 | 类型 | 说明 |
|---|---|---|
| `index` | int | 必填，过渡下标 |
| `from` | string | 可选；换端点时必填，目标状态名 |
| `to` | string | 可选；换端点时必填，目标状态名 |

规则：

- `from` / `to` 必须同时给；只给一个返回 `invalid_params`；
- 两个端点必须已存在，否则 `not_found` + `available`；
- 新端点对与现有其他过渡重复时返回 `conflict` + `existing_index`；
- 换端点时保留原 `AnimationNodeStateMachineTransition` 对象，因此 `advance_condition`、`switch_mode`、`xfade_time`、`priority`、`reset`、`break_loop_at_end` 都不丢；
- 换端点后过渡仍在原 `index`，不追加到链尾；
- 仍是单 action `UndoRedo`，undo/redo 恢复端点与字段；
- `dry_run` 返回新端点预览，不改 live 图。

实现位置：`engine/modules/agent/animation/animation_tools.cpp` 的 `transition.set` 分支。因为 `AnimationNodeStateMachine` 没有“改端点”接口，换端点时先快照整条过渡列表，按原顺序 remove 全部再 `add_transition` 重建，只替换目标 index 的端点。

## 2. G31：TileMap 随机填充

`tilemap.mutate` 新增 operation `cells.random_fill`：

```json
{
  "op": "cells.random_fill",
  "rect": [0, 0, 8, 8],
  "tiles": [
    {"source_id": 0, "atlas": [0, 0]},
    {"source_id": 0, "atlas": [1, 0], "alternative_tile": 0}
  ],
  "probability": 0.5,
  "seed": 123
}
```

规则：

- `rect` 是 `[x, y, width, height]`，面积 1..4096，坐标受 `±1000000` 边界约束；
- `tiles` 1..64 项；每项 `source_id` 必填，`source_id>=0` 必须带非负 `atlas`，可选 `alternative_tile`；`source_id=-1` 表示随机擦除；
- `probability` 0..1，默认 1；每个格独立抽样，未命中计入 `cells_skipped`；
- `seed` 非负整数，默认 0；同 seed + 同 rect + 同 tile 池产生同一布局；
- 所有 tile 引用先按 TileSet 校验，未知 source/atlas 整批拒绝；
- 单次最多 4096 个变更格；整批一个 `UndoRedo` action；
- `dry_run` 只计算并返回 `cells_changed` / `cells_set` / `cells_erased` / `cells_skipped`，不写场景。

实现位置：`engine/modules/agent/tilemap/tilemap_tools.cpp` 的 `cells.random_fill` 分支。随机数用 Godot `RandomNumberGenerator::set_seed` + `randf` / `randi_range`，不使用全局随机源。

## 3. 真机证据

构建：`%TEMP%\g31-build-1.log`，增量 16.93 s，VS 2026 / MSVC 14.52 / Windows SDK 10.0.26100。

| 套件 | 结果 | 日志 |
|---|---|---|
| G30 过渡端点 | 26 passed / 0 failed | `%TEMP%\g30-test-3.out` |
| G31 TileMap 随机填充 | 35 passed / 0 failed | `%TEMP%\g31-test-2.out` |
| G26 状态机图回归 | 65 passed / 0 failed | `%TEMP%\g30-g26.out` |
| G25 AnimationTree 回归 | 55 passed / 0 failed | `%TEMP%\g30-g25.out` |
| G15 TileMap/GridMap 回归 | 113 passed / 0 failed | `%TEMP%\g31-g15.out` |

G30 覆盖：初始两条过渡、dry-run 不动 live、换第一条端点、保留条件/淡入、第二条端点、索引顺序、重复端点 `conflict`、只给 from、缺失端点、越界 index、undo/redo。

G31 覆盖：清空夹具、dry-run、概率 0.5 的计数与格内容、所有格在 rect 内且只来自 tile 池、undo/redo、同 seed 完全一致、不同 seed 不同、probability 0、随机擦除、缺 tiles/空 tiles/概率越界/负 seed/超面积/非对象 tile/缺 atlas/未知 source 的拒绝。

## 4. 边界

- G30 只处理根 `AnimationNodeStateMachine`；嵌套/组状态机仍未覆盖；
- G30 换端点不重建 transition 对象，因此外部已持有的 transition 引用仍有效；但整条过渡列表会被 remove + add，依赖列表指针的代码不应跨调用缓存；
- G31 只做随机填充，没有自动图块/地形匹配（TileSet terrain 需要 terrain set/peering bits 的完整建模）；
- G31 的 `layer` 仍按单条 operation 指定；TileMap 多层跨层批量还没有专门语法，但可以在一个 operations 数组里逐条写不同 `layer`；
- 随机填充不是“地形笔刷”，不会根据邻居修正图块；它只做概率铺格；
- 测试不验证真实渲染画面，只验证 TileMap 数据与撤销栈。
