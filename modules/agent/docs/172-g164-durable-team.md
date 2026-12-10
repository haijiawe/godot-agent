# G164 持久团队：跨重启任务历史与工作模式

G163 让团队有了“今天做什么”的模式，G164 让团队记得“之前做过什么”。目标不是一次派工后清空，而是编辑器关掉再打开，团队页仍能看到上次的成员、任务、结论与中断原因，父代理也能把这段记忆读回上下文。

权限档与工作模式仍分离：G164 只持久化团队记忆和模式选择，不自动提升权限，也不会在重启后无人值守自动调用模型。

## 1. 数据放在哪里

不新增文件，复用 G73a 的项目级 `ChatStore`：

```text
user://agent_chats_<project-root-sha256-前12位>.json
  project_preferences:
    work_mode: "game" | "engine" | "project"
  chats[]:
    team:
      tasks[]:
        id, child_id, role, role_label, task, text, status, error,
        steps, max_steps, tool_calls, started_ms, ended_ms, elapsed_ms, write
```

- 每个会话最多保留最近 **80** 条任务；`task`/`text` 单条最多 6000 字符，`error` 最多 1000。
- `id` 是“子代理 id + 落盘毫秒”，避免重启后 `sub-1` 复用把旧历史覆盖。
- `started_ms`/`ended_ms` 是墙钟毫秒，`elapsed_ms` 是本次进程内的真实耗时；历史不会因为 ticks 归零而出现负耗时。
- 只序列化普通字典/数组/字符串/数字/布尔，不序列化 `LlmAgent` 或 `Subagent` 对象。

## 2. 任务生命周期

| 时点 | 写入 |
|---|---|
| `llm_team_spawn` 成员启动成功 | 追加 `status="running"`，保存原始任务文本、角色、最大步数、是否写权限 |
| `_poll_subagents` 变为 `done/failed/timeout` | 按 `child_id` 找当前 `running` 记录，写结果、错误、步数、工具数、结束时间 |
| `llm_subagent_cancel` / 父会话取消 | 写 `cancelled` 与原因 |
| 编辑器启动 | 上次仍为 `running/starting/waiting_approval` 的记录改成 `interrupted`，错误写“编辑器重启，任务已中断；可由负责人重新派工。” |

“当前运行”仍只认内存里的 `subagents`。历史是投影，不是复活：重启后不会把旧子代理重新挂起来。

## 3. 工作模式恢复

`AgentHost::initialize()` 的顺序改为：

1. 读项目 `.agent/team_policy.json`；
2. 初始化 `ChatStore`；
3. 读 `project_preferences["work_mode"]`：
   - `game` / `engine`：应用内置预设，模式恢复为保存值；
   - `project`：保持项目文件策略；
   - 没有保存值：按项目预设推断，保持 G163 行为。

因此用户在 Workbench 里选过的模式会跨重启保留；保存的 `game/engine` 优先于项目文件里的预设，想重新跟随文件时切回“项目策略”即可。切换成功后 `set_work_mode` 立即写回 `project_preferences`。

## 4. 团队页与父代理记忆

- `llm_team_roster()` 新增 `history`（最近 20 条，按时间倒序）与 `summary.history_tasks/history_done/history_failed/history_interrupted/last_task_status/last_task_label`。
- 团队页空闲时显示“团队待命 · 等待<负责人>派工 · 历史 N 项（跨重启保留）”； roster 行显示“上次：引擎核心 · 完成 · g164_child_done”。
- 成员卡片先按历史里每个角色最新一条任务投影，再用实时子代理覆盖；重启后卡片能显示“完成 / 失败 / 已中断”，不会全是“待命”。
- `AgentsLog` 列出最近 8 条历史（角色、状态、任务、结论）；汇总报告追加最近 8 条历史。
- `llm_context_ambient().team_history` 返回最近 6 条精简任务（角色、状态、任务 240 字符、结果 420 字符），父代理重启后能在自己的上下文里看到团队之前做过什么。

## 5. 真机验收

夹具 `tests/fixtures/g164-persistent-team/` 的项目策略故意写成 `godot-game-team`，用来证明“保存的引擎模式优先于项目文件”。驱动 `tests/g164_persistent_team.py` 用同一个临时项目、同一个 `user://` 目录连续启动编辑器三次：

1. 第 1 次：切 `engine`，派一名 `engine-core` 成员跑完 mock 任务，历史为 `done`，结果 `g164_child_done`。
2. 第 2 次：模式恢复为 `engine`/`godot-engine-team`，历史仍为 1 条且结果可见；团队页出现“历史 1 项”“上次：引擎核心 · 完成 · g164_child_done”；随后再派一名 `renderer`，在成员跑完前退出编辑器。
3. 第 3 次：历史 2 条，最新 `renderer` 记录变为 `interrupted`，错误含“重启”；团队页显示“历史 2 项”“上次：渲染 · 已中断”，卡片“已中断”，父代理 ambient 能看到 2 条历史。

结果：

- headless：`G164_TOTAL_CHECKS=51`，三阶段 14/20/17，`EXIT=0`。
- 真窗口：同样 51 项，`EXIT=0`；截图 `workbench-team-history.png`、`workbench-team-interrupted.png`。
- 回归：G163 61/1 请求、G161 106/7、G162 33/2、G159 91/16、G157 53/2，全部 PASS。
- 静态：`tools/check.py` 123 tools / 12 capabilities / 161 Python 文件；`tools/gen-tool-specs.py --check` OK。
- 构建：`BUILD_EXIT=0`，最终完整增量 `00:01:48.90`。

## 6. 边界

- **任务队列与自动续跑是 G165 能力**：本文记录的 G164 只做到历史恢复与 `interrupted` 标记；任务队列、空闲成员自动领取与重启自动续跑已由 G165 补齐，见 `docs/173-g165-team-queue.md`。
- **记忆按项目/会话隔离**：`ChatStore` 路径带项目根哈希；换项目看不到另一个项目的团队历史。
- **子代理本身没有跨重启记忆**：它们是一次任务一个 `LlmAgent`；跨重启保留的是父会话看到的团队任务账本。
- **不持久化权限档**：只保存 `work_mode`；不会因为上次是全权，这次自动全权。
- 历史是只读审计，不会反向修改场景、资源或撤销栈。

## 7. 代码位置

| 文件 | 改动 |
|---|---|
| `engine/modules/agent/llm/chat_store.h/.cpp` | `Chat::team`、`project_prefs`、团队/偏好清洗、`team_state_of/set_team_state`、`project_preferences/set_project_preferences`、加载/保存/meta |
| `engine/modules/agent/agent_host.h/.cpp` | 任务开始/结束/取消写入、启动恢复模式、`_restore_team_history`、roster/report/ambient 读取历史 |
| `engine/modules/agent/ui/agent_dock.cpp` | 历史投影到角色卡片、空闲页历史列表、上次结果行、已中断状态 |
| `tests/g164_persistent_team.py` | 三阶段跨重启驱动 |
| `tests/fixtures/g164-persistent-team/` | 项目策略、插件配置与 G164 探针 |
| `docs/evidence/g164/` | 构建、三阶段日志、headless/真窗口结果、两张截图 |
