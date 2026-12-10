# G233 递归子代理树：一层编排、只读到底

> 结论：子代理不再只能由根会话派出。`orchestrator` 子代理可以在 depth 1 再派一层只读子代理；depth 2 不再获得 `agent.spawn`，宿主也会拒绝直接调用。

## 1. 规则

| 项 | 规则 |
|---|---|
| 深度 | 根会话的子代理 `depth=1`；它的子代理 `depth=2`；`SUBAGENT_MAX_DEPTH=2`，depth 2 不能再派 |
| 谁可以继续派 | 只有 `roles` 含 `orchestrator` 的子代理；普通 specialist 即使强行调用也会在工具面和执行入口被拒 |
| 工具面 | depth 1 的 orchestrator 子代理追加 `agent.spawn` / `agent.wait` / `agent.cancel` / `agent.list`；仍按角色策略过滤 |
| 执行入口 | 这四个编排工具允许 `editor.control` 能力位穿过子代理只读门；`agent.team` 与审批类工具仍不允许子代理调用 |
| 树字段 | `Subagent` 新增 `parent_child_id` / `root_chat_id` / `depth`；`llm_subagents`、`llm_subagent_wait`、spawn 回包都带 `depth`、`can_spawn` |
| 归属 | 直接父代理管自己的子代理；真实根会话可以 `wait/cancel/pause/resume` 整棵树的后代 |
| 取消 | 取消一个子代理会先取消它的后代；关闭根会话会取消 `root_chat_id` 相同的全部后代 |
| 预算 | 孙代理用量先并入其父代理，再由父代理并入根会话；仍沿用 G152 的逐层吸收，不是原子共享池 |
| 写入 | 递归出来的孙代理仍是只读；写入授权不会沿树下传 |

## 2. 实现位置

| 文件 | 改动 |
|---|---|
| `engine/modules/agent/agent_host.h/.cpp` | `Subagent` 树字段；`subagent_can_spawn` / `is_subagent_orchestration_tool` / `list_subagent_orchestration_tools`；spawn 深度、根会话解析、预算/取消/吸收沿树 |
| `engine/modules/agent/llm/llm_agent.h/.cpp` | `prepare_subagent(..., depth, can_spawn)`；`_build_tools` 追加编排工具；只读门对编排工具开例外 |
| `engine/modules/agent/llm/subagent_tools.cpp` | 无需改协议；`agent.spawn` 继续把当前 `chat_id` 传给宿主 |
| `engine/modules/agent/ui/agent_dock.cpp` | `Agents` 列表按 `depth` 缩进，根会话能看到整棵树 |
| `tests/fixtures/g150-project/...` | `orchestrator` 角色；递归探针；mock LLM 的递归/深度拒绝分支 |

## 3. 验收

- `tests/g150_subagents.py`：**70 PASS / 0 FAIL**，23 个 mock 请求；父工具面 123，admin 只读子代理 36。
- 新增断言：
  - `recursive_child_can_spawn`：depth 1 + `can_spawn=true`；
  - `recursive_grandchild_depth`：depth 2 + `can_spawn=false`；
  - `recursive_depth_denied`：depth 2 强行调用 `agent_spawn` 得到 `policy_denied`；
  - `recursive_depth3_rejected`：直接 `llm_subagent_spawn` 第三层得到 `policy_denied`；
  - mock 请求侧确认 depth 1 的 `agent_spawn` 在场、depth 2 不在场、没有 depth 3 请求。
- 回归：G148 PASS、G149 PASS、G159 91 checks、G1 83/0、`tools/check.py` OK。

## 4. 边界

- 递归只读：不为递归子代理开放写工具，也不接受 `write=true` 的树内再授权。
- 深度固定为 2；提高上限前需要重新评估全局 16 条记录、每父 4 并发和预算吸收的放大效应。
- `agent.team` 的队列/审批仍是根会话编排者的能力；子代理只能用单层 `agent.spawn/wait/cancel/list`。
- Workbench 目前用缩进表达层级；选中后代后的取消/详情按 `root_chat_id` 归属，不再要求直接父会话。
