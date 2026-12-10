# G45 任务清理与保留上限

## 结论

新增第 59 个产品工具 `task.cleanup`（`task.write` / T1 / `dry_run` / 非 editor-only）。它按总条数或最后更新时间清理旧任务，**任何会话的当前计划永不删除**。工具面仍保持“少量高层入口”：一个维护工具覆盖保留策略，不引入 per-task 删除/批量删除等低层动作。

真机 `tests/g45_task_cleanup.py` **30 项 0 失败**。

## 参数

| 参数 | 类型 | 默认 | 说明 |
|---|---|---|---|
| `max_tasks` | int | 50 | 清理后最多保留的任务总数，1..10000 |
| `older_than_ms` | int | 0 | 只清理最后更新时间早于该毫秒数的任务；0 表示不按时间过滤 |

`dry_run=true` 返回同样的 `removed` / `removed_count` / `remaining`，并额外返回 `would_remove`，但不改内存和磁盘。

## 保护规则

1. 所有会话的 `current_task` 都受保护，包括已打开但当前没有调用工具的其他会话。
2. 先按 `older_than_ms` 删除过期候选，再按 `updated_at` 从旧到新删除，直到总数不超过 `max_tasks`。
3. 候选排序以 `updated_at` 升序；时间相同按任务 id 升序，保证结果确定。
4. 当前计划也计入 `remaining`，因此当 `max_tasks` 小于“受保护计划数”时，实际剩余数可能大于 `max_tasks`；这是有意的，不能为了满足上限删掉活计划。
5. 没有任何删除时不重写 `user://agent_tasks.json`；有删除时调用现有 `_save()`。

## 实现

- `engine/modules/agent/core/task_store.h/.cpp`：新增 `cleanup(args, dry_run)`；任务表遍历时先收集候选，排序后按年龄/数量删除，避免遍历中 erase。
- `engine/modules/agent/task/task_tools.h/.cpp`：新增 `tool_task_cleanup` 薄入口。
- `specs/tools/task.toml`：新增第 59 个工具契约，生成器同步 `register_tools.cpp`。

## 真机覆盖

`tests/g45_task_cleanup.py` 使用独立 `G45 Fixture` 项目，覆盖：

- 工具可见与 59 工具总数；
- 连续创建 4 个计划后 dry-run 只报告、不写盘、不丢任务；
- `max_tasks=2` 删除最旧 2 个候选，保留当前计划与较新候选；
- `max_tasks=1` 时仍不能删除当前计划；
- `older_than_ms` 过滤年轻任务，过期后清理旧计划并保留当前计划；
- `max_tasks` / `older_than_ms` 的类型与范围错误；
- 重启引擎后清理结果仍在，二次清理幂等。

日志：`%TEMP%\g45-test-2.out`。编译：`%TEMP%\g45-build-2.log`（exit=0）。

## 边界

- 这是保留策略，不是任务归档：没有导出、压缩或按会话销毁接口。
- 任务仍然只在 `user://agent_tasks.json` 单文件持久化；不做跨进程并发写保护。
- 不清理审计日志、检查点或场景/资源数据，只清理任务记录。
