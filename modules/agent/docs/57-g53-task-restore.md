# G53 任务归档恢复

目标：补上 G47 留下的“只能归档、不能恢复”缺口。仍不新增工具——扩展 `task.cleanup` 的维护入口，让它同时负责清理、归档和恢复。

## 1. 契约

`task.cleanup` 新增：

| 参数 | 类型 | 默认 | 说明 |
|---|---|---|---|
| `restore_path` | string | 空 | `user://agent/...json` 归档路径；非空时进入恢复模式 |
| `restore_ids` | array_string | `[]` | 只恢复指定任务 id；空数组表示恢复归档内全部 |

恢复模式与清理参数互斥：`max_tasks` 必须为默认 50、`older_than_ms` 必须为 0、`archive_path` 必须为空，否则返回 `invalid_params`。

返回：`restore_path`、`restored`、`restored_count`、`skipped_existing`、`skipped_missing`、`skipped_duplicate`、`scanned_count`。`dry_run` 返回 `would_restore`/`would_restore_ids`，不写任务库。

## 2. 实现

- `engine/modules/agent/core/task_store.cpp`
  - `cleanup` 开头解析 `restore_path`/`restore_ids`，非空即进入恢复分支；恢复分支不执行任何删除。
  - 归档必须是 JSON object 且 `tasks` 是数组；逐项校验 `id` 非空、`state` 属于六种状态、`steps`/`acceptance` 是数组、时间戳是数字，否则整批 `invalid_archive`，不部分导入。
  - 已存在 id 跳过并记入 `skipped_existing`；同一归档内重复 id 记入 `skipped_duplicate`；`restore_ids` 请求但归档中不存在的 id 记入 `skipped_missing`。
  - 恢复后把 `task-<n>` 的数字后缀推进 `counter`，避免之后 `task.plan` 重新发出同 id。
  - 有实际恢复才 `_save()`；dry-run 不写 `user://agent_tasks.json`。
  - 路径校验抽成 `_valid_task_json_path(path, field, error)`，归档与恢复共用同一套 `user://agent/`、`.json`、禁止 `..`/反斜杠规则。
- `specs/tools/task.toml`：`task.cleanup` summary 改为“prune, archive or restore”，新增两个参数。
- 工具面仍 **59 个产品工具 / 12 个能力位**。

## 3. 测试

`tests/g53_task_restore.py` 使用独立 `G53 Fixture` 用户目录：

- 建 4 个计划，`max_tasks=2` 归档 2 个；归档文件内 `task_count=2`，被删任务 `task.status` 不存在。
- `restore_ids` 指定一个 id 做 dry-run：`would_restore=1`，任务仍不存在；实际恢复后标题/状态保持，重复恢复进入 `skipped_existing`。
- 全量恢复把第二个任务带回；不存在路径 `not_found`，malformed JSON `invalid_archive`，与 `max_tasks` 混用 `invalid_params`，`res://` 路径 `invalid_params`，未知 id `skipped_missing`。
- 恢复后新建计划 id 不与恢复 id 冲突；关闭并重启引擎后恢复的任务仍可读。

结果：27/0。日志 `%TEMP%\g53-test-2.out`；构建 `%TEMP%\g53-build-2.log`。回归：G47 34/0、G45 30/0、G37 10/0。

## 4. 边界

- 只恢复 v2 自己写出的任务归档格式（`version=1` 的 object + `tasks` 数组）；不做 v1 任务导入、压缩或加密。
- 恢复不重建 `current_task` 绑定；恢复出的任务按显式 `task_id` 读取，不会被自动设为某个会话的当前计划。
- 仍没有跨进程并发写保护；同一 `user://agent_tasks.json` 被两个进程同时写时，后写覆盖先写。
