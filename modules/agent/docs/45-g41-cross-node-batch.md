# G41 `tilemap.mutate` / `gridmap.mutate` 跨节点批量

> 状态：已完成。真机 `tests/g41_cross_node_batch.py` 36 项 0 失败（`%TEMP%\g41-test-2.out`，构建 `%TEMP%\g41-build2.log`）。

## 1. 契约变化

`tilemap.mutate` 与 `gridmap.mutate` 的 `node` 从必填改为可选，新增 `nodes`（字符串数组）。

| 参数 | 类型 | 说明 |
|---|---|---|
| `node` | string | 单节点路径，兼容旧调用 |
| `nodes` | array_string | 1–16 个节点路径；提供后忽略 `node` |
| `operations` | array | 同一组操作按顺序应用到每个目标 |
| `layer` | int | 仅 `tilemap.mutate`，每个目标使用同一层号 |
| `base_version` | int | 乐观并发校验，按第一个目标的场景版本 |

## 2. 行为

- 先解析并校验全部目标（类型必须是 `TileMapLayer` / `GridMap` 或 legacy `TileMap`；
  `tilemap.mutate` 的 legacy 多层通过 `layer` 选层），任一目标不存在或类型不对即
  `not_found` / `invalid_params`，**不会写入任何目标**；
- 目标数上限 16；`nodes` 为空、超过 16、含非字符串项均 `invalid_params`；
- 同一组 `operations` 依次应用到每个目标；所有 cell 变更累计后仍受单次 4096 上限约束；
- 全部变更提交为**一个** `UndoRedo` action，一次 `editor.undo` 撤销所有目标；
- 返回新增 `nodes`（逻辑路径数组）与 `target_count`；`cells_changed` 等计数是全部目标之和；
- `node` 单节点路径行为不变，返回 `target_count=1`；
- `dry_run` 只计算变化，不写任何目标。

## 3. 边界

- 只支持同一场景内的多个节点；跨场景批量不在本次范围；
- 每个目标执行完全相同的 operations；逐节点不同参数已由 G44 的 `targets` 补上；
- `base_version` 只校验第一个目标所在场景，不逐个节点做版本比对；
- legacy `TileMap` 的多层仍用 `layer` 参数选层；`TileMapLayer` 的 `layer` 必须为 0
  （与 G35 一致）。
