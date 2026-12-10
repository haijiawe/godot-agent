# 48 — G44 逐节点 TileMap/GridMap 批量

> 状态：完成。构建 `%TEMP%\g44-build-2.log` exit=0；`tests/g44_per_node_batch.py` **46/0**（`%TEMP%\g44-test-4.out`）。工具面不变，仍 58 个产品工具。

## 1. 目标

G41 的 `nodes` 只能把同一组 `operations` 应用到 1–16 个节点。G44 增加 `targets`，让每个节点带自己的 operations 与默认 layer，同时保持：

- 所有目标先解析、校验，任一失败不写任何 live cell；
- 全部变更仍是一个 `UndoRedo` action；
- 单节点 `node`、同参数 `nodes`、顶层 `layer`、`base_version` 全部兼容。

## 2. 请求形状

`tilemap.mutate` 与 `gridmap.mutate` 新增互斥参数 `targets`：

```json
{
  "targets": [
    {"node": "/root/Main/Ground2", "operations": [{"op": "cells.terrain_connect", "cells": [[0,0],[1,0]], "terrain_set": 0, "terrain": 0}]},
    {"node": "/root/Main/Ground", "layer": 1, "operations": [{"op": "cells.fill", "rect": [4,4,2,2], "source_id": 0, "atlas": [1,0]}]}
  ]
}
```

规则：

| 规则 | 说明 |
|---|---|
| 条目数 | 1–16 |
| `node` | 必填，逻辑路径；同一调用内不得重复 |
| `operations` | 必填，1–256 条；每条仍走原有单 operation 校验 |
| `layer` | 仅 `tilemap.mutate` 支持；作为该 target 内未显式给 `layer` 的 operation 的默认值 |
| 互斥 | `targets` 不能与 `node`、`nodes`、`operations` 同用；`layer` 因契约默认值总会出现在 args 中，不作为冲突项，顶层值在 per-node 模式忽略 |
| 其他参数 | `base_version` 仍可选，按第一个目标场景根校验 |

`gridmap.mutate` 的 target 不接受 `layer`；给了返回 `invalid_params`。

## 3. 语义

1. 解析 `targets`：检查类型、空数组、超过 16、重复节点、空 operations、单 target 超过 256、layer 类型/范围。
2. 逐目标解析场景节点与 TileMapLayer/TileMap/GridMap 类型；任一节点不存在或类型不对，整批失败。
3. 逐目标逐 operation 校验并生成 `TileChange` / `GridChange`；`target_index` 记录归属，供 undo 恢复。
4. `cells.terrain_*` 仍是“该 target 的唯一 operation”；不同 target 可以分别使用地形或普通 cell 操作。
5. 全部通过后，一个 `UndoRedo` action 提交所有 target 的变更；`dry_run` 只生成 diff。
6. 返回 `batch_mode="per_node"`、`target_count`、`nodes`、`operation_count`（所有 target 的 operation 总数）；同参数模式返回 `batch_mode="shared"`。

## 4. 边界

- 单调用最多 16 个 target、每个 target 最多 256 条 operation；全部 target 的变更仍受 4096 cell 上限约束。
- `targets` 只能在同一编辑场景内；跨场景批量仍不支持。
- 重复节点被拒绝，避免同一 cell 在一次 action 里产生相互覆盖的 do/undo 记录；需要顺序叠加时拆成两次调用。
- 顶层 `layer` 在 per-node 模式被忽略；每个 target 的默认 layer 写在 target 对象里。
- 不改变 `tilemap.mutate` / `gridmap.mutate` 的能力位、分级、确认门与 `undo=true`。

## 5. 验证

`tests/g44_per_node_batch.py` 真机 46 项：

- 两个 TileMapLayer 不同 operations：dry-run、实写、单 action undo/redo；
- 两个 GridMap 不同 operations：dry-run、实写、单 action undo/redo；
- 一个 target 地形自动铺设 + 另一个 target 普通 cell 写入，单 action undo；
- `targets` 与 `operations` 混用、空 targets、重复节点、缺失节点、grid target 带 layer、第二个 target 非法 operation 均整批拒绝，且 live cell 不变；
- 单节点与 `nodes` 同参数路径回归（G41/G42）。

同构建回归：G15 113、G33 29、G35 28、G41 36、G42 34，均 0 失败。

## 6. 与 G41/G42 的关系

- G41：`nodes` + 同一组 `operations`；适合“给所有地面铺同一种 tile”。
- G44：`targets` + 每节点不同 `operations`；适合“每层/每块地不同 tile、不同地形、不同清理范围”。
- G42：地形自动铺设；G44 让它可与其他节点的普通 cell 操作合并在一个 action 里。
