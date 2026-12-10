# G148 团队策略：项目级角色与工具白名单

> 目标：把“谁能用哪些工具”从每个会话的临时偏好，提升为随项目提交、可审计、默认拒绝的团队策略。

## 1. 产品口径

G112 的 `tool_preferences` 解决“这个会话里这个工具总是允许/拒绝”，但它是**会话级**的：换一个会话、换一个人、换一台机器就失效。G148 增加**项目级角色**：

- 项目根目录 `.agent/team_policy.json` 定义角色、默认角色和每个角色的工具白名单/黑名单；
- 每个 Workbench 会话绑定一个角色，角色随会话持久化；
- 新会话使用策略的 `default_role`；
- LLM 请求只携带该角色可见的工具 schema；
- 工具执行入口再做一次硬校验，模型即使猜到被隐藏的工具名也拿不到执行；
- 没有 `chat_id` 的调用（外部桥、默认会话）使用 `default_role`；
- 策略文件可热重载，不需要重启编辑器。

策略是**能力位/权限档之上的第二层上限**，不是替代品：`read-only`/`write`/`danger` 仍然先决定工具是否可见，团队策略只能进一步缩小，不能放大。

## 2. 文件格式

```json
{
  "version": 1,
  "default_role": "viewer",
  "roles": {
    "viewer": {
      "description": "只读巡检",
      "allow": ["scene.query", "workspace.read", "workspace.search"]
    },
    "editor": {
      "description": "可编辑，但不能应用补丁",
      "allow": ["*"],
      "deny": ["workspace.apply_patch"]
    },
    "admin": {
      "description": "完整项目权限",
      "allow": ["*"]
    }
  }
}
```

规则：

- `roles` 必须是非空对象；每个角色可以写成裸数组（等价于 `allow`）或对象。
- `allow` 缺省/空数组 = 该角色不允许任何工具（默认拒绝）。
- `deny` 优先于 `allow`；`deny` 命中即拒绝。
- 模式只有三种：精确工具名、`前缀*`、`*`。
- `default_role` 缺省时取文件中的第一个角色；写了一个不存在的角色名会让整份策略无效。
- `version` 目前只接受 `1`。
- 文件不存在 = 不启用团队策略（兼容旧项目）；文件存在但 JSON/字段无效 = **fail closed**，所有工具被拒绝，Workbench 显示“策略无效（全部拒绝）”。

## 3. 执行点

| 层 | 行为 |
|---|---|
| `AgentHost::_load_team_policy()` | 启动时加载 `project_root/.agent/team_policy.json`；`--agent-team-policy=` 可覆盖路径 |
| `ChatStore` | `Chat` 新增 `role`，随 `user://agent_chats_<project-hash>.json` 持久化 |
| `AgentHost::llm_set_role()` | 只接受策略里定义的角色；写入当前会话；刷新 Workbench |
| `AgentHost::llm_new_chat()` | 新会话写入 `default_role` |
| `AgentHost::chat_team_role()` | 会话角色为空/未知时回退 `default_role` |
| `LlmAgent::_build_tools()` | 用 `list_tools_for_role(session, role)` 生成请求工具面 |
| `LlmAgent::_run_pending_tool_calls()` | 执行前检查；拒绝时追加 `code=policy_denied` 的 tool message，不是 `confirmation_required` |
| `AgentHost::_call_tool_in_session()` | 最终硬校验；`chat_id` 为空时按 `default_role`；拒绝返回 `policy_denied` |
| `AgentHost::is_tool_visible_default()` | 外部桥快速读路径同样按 `default_role` 过滤 |
| `ui_command reload_team_policy` | 重新读文件；Workbench 设置里有同名按钮 |

`llm_state()` 新增 `team_role`、`team_policy_loaded`、`team_policy_valid`、`team_default_role`；`team_policy()` 返回完整角色摘要供 Workbench/测试读取。

## 4. Workbench

- 会话标题行下方新增“角色”选择器，显示 `角色名（默认） · allow N / deny M`；
- 切换角色立即写当前会话并刷新；
- 设置面板新增“团队策略（项目级）”与“重载 `.agent/team_policy.json`”按钮；
- 策略未配置时选择器禁用并显示“不限制”；策略无效时显示“全部拒绝”；
- 角色切换不改模型配置、不改 `EditorSettings`、不写项目文件。

## 5. 边界

- 不新增工具；工具面仍是 117 个 / 12 个能力位。
- G148 本身只做单角色，不支持角色继承或按参数级策略；会话多角色并集已由 G149 扩展（见 [157-g149-multi-role.md](157-g149-multi-role.md)），旧单角色 API/JSON 仍兼容。
- 角色只控制工具 allow/deny；审批策略（逐次批准、超时）仍由 G112/G147 管。
- 外部桥没有 per-client 角色字段；无 `chat_id` 的调用统一使用 `default_role`，G146 的 per-client `allow_tools` 仍是更外层限制。`tools/list` 为兼容 G146 保持共享快照，被拒绝的调用在 `tools/call` 返回 `policy_denied`。
- 策略文件热重载只影响后续工具面/调用；已经在 `waiting_approval` 的调用在批准执行前会重新检查，角色被降级后不会执行。
- 不把策略当作沙箱：路径沙箱、能力位、确认门、UndoRedo 仍然独立生效。
- 策略失效时选择器不允许切换角色，避免在错误配置上继续放权。

## 6. 验收

- 新增 `tests/g148_team_policy.py` + `tests/fixtures/g148-project`：**67 PASS / 0 FAIL**。
  - 策略加载、默认角色、三角色数量、路径；
  - viewer 只读、editor `deny` 覆盖 `allow`、admin 全量、未知角色回退默认；
  - `list_tools_for_role` 的可见工具差异；
  - viewer 直接调用写工具 `policy_denied` 且不落盘；
  - editor 被 `deny` 拦、admin 走到 `confirmation_required`；
  - 新会话默认角色、角色跨会话持久、`llm_state.team_role`；
  - mock LLM 请求体里没有 `workspace_apply_patch`，模型强行调用后 tool message 为 `policy_denied`、文件不存在；
  - 无 `chat_id` 的默认会话同样被 `default_role` 拒绝；
  - 写坏 JSON 后 `reload` 返回 `invalid_policy`，读工具也被拒绝（fail closed）；恢复文件后重新放行；
  - Workbench `ChatRoleSelect` 存在、三项、默认选中 viewer、切换 editor 生效、`ChatRoleStatus` 存在。
- 回归：`g5_llm.py`、`g6_workbench.py`、`g7_external.py`、`g72_approval.py` 全 PASS；`tools/check.py` 117 tools / 12 capabilities / 151 Python files OK。
- 证据：`docs/evidence/g148/`。

## 7. 复现

```powershell
D:\Dev\Python315\python.exe tests\g148_team_policy.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe --keep
```

构建必须带 `module_agenthost_enabled=no`，否则旧的 `modules/agenthost` 与产品模块都注册 `AgentHost`，启动即撞名。
