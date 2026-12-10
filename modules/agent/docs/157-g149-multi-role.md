# G149 多角色会话：allow 并集与 deny 优先

> 目标：在 G148 单角色团队策略之上，让一个会话绑定多个项目角色，同时保持旧角色 API 与 Workbench 单角色选择器兼容。

## 1. 产品口径

G148 解决“会话属于哪个角色”，但真实项目里一个会话经常需要两种能力：例如只读巡检 + 允许批量编辑，但不允许应用补丁。G149 把会话角色从单个字符串改成角色集合：

- 一个会话最多绑定 8 个角色；角色名 1..64 字符，去重，保留选择顺序。
- 权限计算：所有选中角色的 `allow` 取并集；**任一**选中角色的 `deny` 命中工具，立即拒绝。
- 未知角色、空字符串、非字符串项被忽略；过滤后没有已知角色时回退 `default_role`。
- 没有策略文件 = 不限制；策略文件存在但无效 = 全部拒绝（沿用 G148 fail closed）。
- 旧单角色 API 与旧 ChatStore JSON 保持可用；旧字段 `role` 继续写出，新字段 `roles` 同时写出。

多角色不是“角色继承”，也不是“每次调用选一个角色”：它是**同一会话的权限并集**，冲突时 deny 优先，避免两个角色叠加后意外放大权限。

## 2. 权限语义

以 G148 的三角色策略为例：

| 角色集合 | `scene.query` | `workspace.batch` | `workspace.apply_patch` |
|---|---|---|---|
| `viewer` | allow | deny | deny |
| `editor` | allow | allow | deny |
| `admin` | allow | allow | allow |
| `viewer + editor` | allow（并集） | allow（并集） | deny（editor 的 deny 优先） |
| `viewer + admin` | allow | allow | allow（admin allow，无人 deny） |
| `viewer + missing` | allow | deny | deny（未知角色被忽略） |
| `[]` | 回退 `viewer` | 回退 `viewer` | 回退 `viewer` |

`TeamPolicy::allows(Array, tool)` 的实现顺序：

1. 未加载策略 → `true`；策略无效 → `false`。
2. `resolve_roles()` 过滤未知/空/非字符串角色并去重；结果为空则放入 `default_role`。
3. 扫描所有选中角色的 `deny`，任一命中 → `false`。
4. 扫描所有选中角色的 `allow`，任一命中 → `true`。
5. 都没命中 → `false`。

## 3. 数据与 API

| 层 | 变化 |
|---|---|
| `ChatStore::Chat` | `String role` → `Array roles`；JSON 同时写 `role`（第一个）与 `roles`（数组） |
| `ChatStore` | 新增 `roles_of(id)`、`active_roles()`、`set_roles(id, roles)`、`create_chat(title, roles)`；`_sanitize_roles()` 做字符串/长度/去重/上限校验 |
| `ChatStore` 兼容 | `_load()` 优先读 `roles`；没有 `roles` 时回退旧 `role` 字符串；`set_role()` 等价于单元素 `set_roles()` |
| `AgentHost` | 新增 `llm_set_roles(chat_id, roles)`、`chat_team_roles(chat_id)`、`team_policy_allows_roles(roles, tool)`、`list_tools_for_roles(session_id, roles)` |
| `AgentHost` 兼容 | `llm_set_role()` = 单元素 `llm_set_roles()`；`chat_team_role()` = 第一个角色；`team_policy_allows(role, tool)` / `list_tools_for_role()` 内部转单元素数组 |
| `llm_set_roles` 校验 | 策略已加载且有效；非空数组；最多 8 项；每项必须是字符串，trim 后 1..64 字符；角色必须存在；去重后写盘 |
| `llm_new_chat` | 有 `default_role` 时写入单元素 `roles`；无策略时为空数组 |
| `LlmAgent::_build_tools()` | 用 `chat_team_roles()` + `list_tools_for_roles()` 生成请求工具面 |
| `LlmAgent::_run_pending_tool_calls()` | 执行前用 `team_policy_allows_roles()` 硬拦截；拒绝 tool message 带 `roles` |
| `AgentHost::_call_tool_in_session()` | 有 `chat_id` 用会话角色集合；无 `chat_id` 用 `default_role`；拒绝返回 `policy_denied`，data 同时含 `roles` 与 `role`（第一个） |
| `llm_state()` | 同时返回 `team_roles`（数组）与 `team_role`（第一个，旧兼容） |

`llm_set_roles` 返回：

```json
{
  "ok": true,
  "code": "ok",
  "chat_id": "chat_3",
  "team_roles": ["viewer", "editor"],
  "team_role": "viewer"
}
```

空数组、超过 8 个、未知角色、非字符串项均返回 `invalid_params`，不会写入 ChatStore，也不会回退默认角色放权。

## 4. Workbench

- 保留 G148 的 `ChatRoleSelect`（OptionButton）：三项、默认 viewer、切换后把会话重置为单角色；G148 回归继续通过。
- 新增 `ChatRolesMenu`（MenuButton）：popup 为 checkable items，每项 metadata 存角色名；勾选/取消即调用 `llm_set_roles`。
- 多角色时状态显示 `当前 viewer + editor（2 个角色）`；菜单标题显示 `多角色（2）`。
- 取消最后一个角色时拒绝写盘，状态提示“至少保留一个角色”，不静默放权。
- 策略未配置时菜单禁用并显示“不限制”；策略无效时禁用并显示“全部拒绝”。
- `ChatRoleStatus` 继续保留，G148 断言不变。

## 5. 边界

- 不新增工具；工具面仍 117 个 / 12 个能力位。
- 多角色只控制工具 allow/deny；审批策略、路径沙箱、能力位、确认门、UndoRedo 仍独立生效。
- 外部桥没有 per-client 角色数组字段；无 `chat_id` 的调用仍使用 `default_role`，G146 的 per-client `allow_tools` 仍是更外层限制。`tools/list` 保持共享快照，实际调用被角色集合策略拒绝时返回 `policy_denied`。
- 策略热重载只影响后续工具面/调用；等待审批的调用在批准执行前仍会重新检查。
- 多角色是并集，不是继承；角色之间的 `deny` 不会被另一个角色的 `allow` 覆盖。

## 6. 验收

- 新增 `tests/g149_team_roles.py` + `tests/fixtures/g149-project`：**72 PASS / 0 FAIL**。
  - 纯策略：viewer+editor 并集、editor deny 覆盖、viewer+admin 解锁 patch、未知角色忽略、空集合回退默认。
  - 工具面：并集包含只读与 editor 写工具、排除 patch；admin 并集包含 patch 且工具更多。
  - 新会话默认 `roles=["viewer"]`；空数组/未知角色/非字符串/9 个角色全部拒绝。
  - `llm_set_roles` 去重保序、`chat_meta.roles`、`chat_team_roles`、`llm_state.team_roles/team_role`。
  - 角色重置、跨会话持久、`llm_set_role` 单角色兼容。
  - viewer+editor 直接调用 patch 返回 `policy_denied` 且 data 带 `roles`、文件不落盘；viewer+admin 走到 `confirmation_required`。
  - mock LLM 收到的 union 工具面不含 `workspace_apply_patch`，强行调用后 tool message 为 `policy_denied`，文件不存在。
  - Workbench `ChatRolesMenu` 三项、viewer/editor metadata、当前角色勾选；勾选 editor 得到 `viewer + editor`，取消 viewer 得到 `editor`，取消最后一个被拒；`ChatRoleSelect` 切换仍重置为单角色。
  - 写坏策略后菜单禁用、状态“全部拒绝”；恢复后菜单重新可用。
- 回归：`g148_team_policy.py` 67/0、`g5_llm.py`、`g6_workbench.py`、`g7_external.py`、`g72_approval.py` 全 PASS。
- 静态检查：`tools/check.py` 117 tools / 12 capabilities / 152 Python files，OK。
- 证据：`docs/evidence/g149/`。

## 7. 复现

```powershell
D:\Dev\Python315\python.exe tests\g149_team_roles.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe --keep
```

构建必须带 `module_agenthost_enabled=no`，否则旧的 `modules/agenthost` 与产品模块都注册 `AgentHost`，启动即撞名。
