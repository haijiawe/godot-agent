# G35 legacy TileMap 多层跨层批量

> 状态：已实现并真机验收。**不新增工具**；本文只补 `tilemap.mutate` 的
> 多层批量契约与证据。

## 1. 契约

`tilemap.mutate` 每个 operation 都可以带 `layer`，一次调用可以混排多个 legacy
`TileMap` 层：

```json
{
  "node": "/root/Main/LegacyLayers",
  "operations": [
    {"op": "cell.set", "layer": 0, "x": 2, "y": 0, "source_id": 0, "atlas": [0, 0]},
    {"op": "cell.set", "layer": 1, "x": 2, "y": 1, "source_id": 0, "atlas": [1, 0]},
    {"op": "cell.set", "layer": 2, "x": 2, "y": 2, "source_id": 0, "atlas": [0, 0]}
  ]
}
```

- 未写 `layer` 时使用顶层 `layer`（默认 0）；
- 每个 `layer` 先做存在性检查；越界整批 `invalid_params`，不写 live；
- 所有 operation 共用一个 `UndoRedo` action；一次 undo 回退所有层，一次 redo 恢复；
- `dry_run` 只计算 `cells_set` / `cells_erased` / `cells_skipped`，不改任何层。

边界：这只覆盖 legacy `TileMap` 的多层。`TileMapLayer` 每个节点只有一层，
跨多个 `TileMapLayer` 节点仍要多次调用；跨多个 `GridMap` 节点也仍要多次调用。

## 2. 夹具

`tests/fixtures/g15-project/g35_layers.tscn`：

- legacy `TileMap`，3 层：`Ground` / `Decor` / `Overhead`；
- `Ground` 初始 1 个 cell（`1,1`），`Decor` 与 `Overhead` 为空；
- 共用 G15 的 `TileSet`，tile 0:0 与 1:0 可用。

## 3. 真机证据

| 项 | 结果 |
|---|---|
| `tests/g35_tilemap_layers.py` | **28/0**；`%TEMP%\g35-test-3.out` |
| 3 层识别 | `layers_count=3`，层名 `Ground/Decor/Overhead` |
| dry-run | `cells_set=3`、`undo_recorded=false`，三层均未变 |
| 越界 layer=3 | `invalid_params`，同批 layer 0 也未写 |
| 批量写入 | 一次 `cell.set` × 3 层，`undo_recorded=true` |
| undo | 一次撤销回到 1/0/0 个 cell |
| redo | 一次重做恢复三层的新 cell |

同构建未发现产品代码变化；G15 113/0、G34 16/0 仍是当前回归基线。

## 4. 计数

| 项 | 值 |
|---|---|
| 二进制 / 契约 | **55 tools / 12 capabilities** |
| `tools/check.py` | 55 tools / 12 capabilities / 42 Python files |
| `tools/gen-tool-specs.py --check` | OK，55 tools |

## 5. 未覆盖

- TileMap 自动图块/地形；
- 跨多个 `TileMapLayer` 节点或跨多个 `GridMap` 节点的一次批量。
