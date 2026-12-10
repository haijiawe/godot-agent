# G159 团队受控写入与父代理审批

> 目标：G158 的团队成员只能读。真实引擎开发里，负责人需要让某个成员改一个文件、跑一次批量写入，但不能把整个写权限一次性交出去。G159 把“成员写入”做成父代理按任务授权、逐次审批的受控操作。

## 1. 权限模型

`agent.spawn` 仍是只读子代理，语义不变。只有 `agent.team action=spawn` 且父会话包含 `orchestrator` 时，任务对象才允许带：

```json
{
  "role": "engine-core",
  "task": "把结果写到 res://g159_out/write.txt",
  "write": true,
  "write_tools": ["workspace.batch"],
  "write_paths": ["res://g159_out/"]
}
```

| 字段 | 规则 |
|---|---|
| `write` | 缺省 `false`；`false` 时出现 `write_tools` / `write_paths` 返回 `invalid_params`，避免“看起来授权了、实际没授权” |
| `write_tools` | 必须是 registry 里真实存在、`_is_write_tool()` 为真、且不被当前角色策略拒绝的写工具；禁止 `agent.*`，防止子代理嵌套组队。空数组表示该角色允许的全部写工具 |
| `write_paths` | 只接受 `res://` / `user://` 前缀，拒绝包含 `..` 的路径；空数组表示项目沙箱内全部路径 |

子代理记录保存 `write_enabled`、`write_tools`、`write_paths`、`writes_approved`、`writes_rejected`。`agent.list` / `agent.team action=status` / `llm_subagents` 都返回这些字段，`read_only` 由“是否授予写权限”动态计算，不再固定为 `true`。

## 2. 每一次写都要父代理批准

子代理调用非 `.read` 工具时，`AgentHost::_call_tool_in_session` 依次检查：

1. 子代理存在且 `write_enabled=true`；
2. 工具在 `write_tools` 白名单内；
3. 参数里出现的所有 `res://` / `user://` 路径都在 `write_paths` 内；路径按 `/` 拆段后任何一段是 `..` 直接拒绝，防止 `res://g159_out/../forbidden/` 这类字面前缀绕过；
4. 参数校验通过后，强制签发一次性 confirmation token；
5. 返回 `confirmation_required`，data 带 `action="team_write"`、`child_id`、`scope_tools`、`scope_paths`。

子代理的 `LlmAgent` 收到后进入 `PHASE_WAITING_APPROVAL`，`pending_approval` 带 `parent_approval=true`、`actor="team_lead"`、`child_id`、`scope_tools`、`scope_paths`。子代理自己的 `allow` 偏好不会自动放行写调用，只有父代理的 `agent.team action=approve` 能推进。

`agent.team` 新增：

```text
action=approve
child_id=<子代理 id>
approve=true|false
reason=<拒绝原因，可选>
```

`approve` 只允许父会话的 `orchestrator` 调用，只能批准属于当前父会话、状态 `running`、且 `pending_approval.parent_approval=true` 的子代理。批准返回 `actor="team_lead"`；拒绝返回 `rejected_by_parent`，子代理继续下一轮模型请求，不落盘。

## 3. 为什么写入要延后一帧

`agent.team` 本身是一个写工具，调用期间会话持有写事务。父代理在 `agent.team action=approve` 里如果同步执行子代理的 `workspace.batch`，会立刻撞上：

```json
{"ok":false,"code":"busy","message":"session already has an active write transaction",
 "data":{"active_tool":"agent.team"}}
```

所以 G159 把“批准”和“执行”拆开：

- `LlmAgent::approve(..., actor="team_lead")` 只记录批准、清空 pending、置 `team_write_ready=true`，不执行工具；
- `AgentHost` 把 child id 放进 `deferred_team_writes`；
- 下一帧 `_on_process_frame` 先 `_resume_deferred_team_writes()`，再轮询子代理；
- `LlmAgent::resume_team_write()` 复用原 confirmation token 执行写工具。

这条链在 G159 真机测试里验证过：批准前 `res://g159_out/write.txt` 不存在；批准后文件内容为 `g159-ok`，子代理 `writes_approved=1`。

## 4. Workbench

团队页在原有实时卡片上增加写状态：

- 卡片副标题：`等待批准 · workspace.batch`（橙色）；tooltip 增加“等待批准：工具（调用 id）”与“权限：受控写入 / 只读”；
- 团队头状态行：`团队成员 · 已派出 N 名成员 · M 名运行中 · K 个写入等待批准 · 结果只在负责人会话内可见`；
- 成员列表行：`等待批准 / 受控写 / 只读` 标记；
- 成员详情：显示权限、等待批准的工具、调用 id、args JSON，并提示“负责人执行 approve 后才会执行”；
- 汇总报告：成员行显示“写权限 ·”或“只读 ·”，标题带“待批准写入 N”，正文列出待批准工具与调用 id。

## 5. 验收

```powershell
D:\Dev\Python315\python.exe tests\g159_write_team.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe
```

结果：

- `G159_CHECKS=74`
- `G159_FAILURES=0`
- `G159_RESULT=PASS`
- `G159_MOCK_REQUESTS=12`

构建前提：引擎检出里必须带 `module_agenthost_enabled=no`。如果构建树里还留着 v1 的 `modules/agenthost` 链接，两个模块会同时注册 `AgentHost`，v1 的旧 dock 会抢占右侧面板，导致 G159 的 Workbench 截图看起来是旧 UI（见 AGENTS 8.36）。最终证据使用 `platform=windows target=editor accesskit=no d3d12=no module_agenthost_enabled=no -j6` 构建，`BUILD_EXIT=0`。

- 覆盖：
  - 授权预览 `read_only=false` / `write_count=1`；
  - `write=false` 带 `write_tools` → `invalid_params`；
  - 批准前不落盘、子代理 `running`、Workbench 卡片/状态行/成员行显示等待批准；
  - `agent.team approve` dry-run 与真实批准，`actor=team_lead`；
  - 批准后文件内容 `g159-ok`、子代理完成、`writes_approved=1`；
  - 拒绝后文件不存在、子代理继续完成、`writes_rejected=1`；
  - 路径越界直接 `policy_denied`，不出现 pending；
  - 只读成员写调用直接 `policy_denied`；
  - 工具越界（`patch-docs` 只授权 `workspace.apply_patch`，mock 调 `workspace.batch`）直接 `policy_denied`；
  - 路径穿越（`res://g159_out/../forbidden/traverse.txt`）直接 `policy_denied`，不出现 pending，范围外文件不存在；
  - 团队子代理不进入 `llm_chats()` 会话列表。

回归：

- G157 53 项 PASS；
- G6 PASS；
- G148 PASS；G149 PASS；G150 16 请求 / 父 123 / 子 36 PASS；
- G155 45/45 PASS（顺带修复 `engine.build` 复用 job id 时读到上次 `exit.txt` 的陈旧状态；连续两次重跑均通过）；
- G154 pack 83 + merge 88 PASS；
- `tools/check.py`：`123 tools / 12 capabilities / 157 Python files`，`checks: OK`；
- `tools/gen-tool-specs.py --check`：`tool-contracts: OK`；
- `BUILD_EXIT=0`。

截图（真编辑器窗口）：

![等待父代理批准](evidence/g159/workbench-write-approval.png)

![汇总报告中的写权限](evidence/g159/workbench-write-report.png)

## 6. 边界

- 当前批准入口是父代理的 `agent.team action=approve`；G160 已在 Workbench 团队页补“批准写入 / 拒绝写入”人工入口（`docs/168`），父代理入口保持不变。
- `write_tools` / `write_paths` 为空时是“角色允许的全部写工具 / 沙箱内全部路径”，适合受信负责人，但不是最小权限；生产任务应显式给出范围。
- 子代理不能把 `agent.*` 当写工具，因此不支持嵌套组队。
- 批准后写入在下一帧执行，状态会短暂显示“执行中”；这是有意避开 `agent.team` 的写事务锁。
- 本次没有改工具数量：`agent.team` 增加 action 和参数，工具面仍 123 / 能力位 12。
- G160 在同一测试驱动上把断言从 74 扩到 91（16 次 mock 请求），新增人工批准/拒绝链路；见 `docs/168`。
