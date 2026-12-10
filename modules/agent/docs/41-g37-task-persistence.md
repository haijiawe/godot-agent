# G37 任务持久化

> 状态：已完成。真机 `tests/g37_task_persistence.py` 10 项 0 失败（`%TEMP%\g37-test-1.out`，构建 `%TEMP%\g37-build.log`）。

## 1. 行为

`TaskStore` 把任务写入 `user://agent_tasks.json`，文件包含 `version`、`counter` 与
`tasks`。`task.plan`、`record_tool_result`、`task.verify`、`release_session` 都会落盘。
断线或编辑器重启后，任务计划、步骤状态与验收证据仍在。

`task.status` 区分两种读法：

- 显式 `task_id`：可按 id 读旧会话或磁盘恢复的任务；
- 不带 `task_id`：仍严格按当前会话找“当前任务”，不会把别的会话任务当成自己的。

`release_session` 不再删除该会话任务，只清空 `current_task`，因此会话结束不等于任务丢失。
任务 id 由持久化 `counter` 递增，重启后不会复用旧 id。

## 2. 边界

- 文件位于 `user://`，按项目名分目录；同一项目共享，跨项目隔离。
- 当前没有任务数量上限或自动清理策略；长期使用需要外部清理或后续加保留策略。
- 持久化是同步小文件写入，任务数量大时需关注主线程开销。
