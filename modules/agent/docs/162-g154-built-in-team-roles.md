# G154 内置职能角色包：godot-team

> 目标：在 G148/G149 的团队策略之上，给产品内置一组可直接使用的**职能角色**，让父代理、子代理和 Workbench 会话都能按“场景 / 脚本 / 资源 / UI / QA / 编排”分工，而不是只靠 viewer/editor/admin 三个通用权限角色。

## 1. 用法

项目根 `.agent/team_policy.json` 只需要写一个预设名：

```json
{
  "version": 1,
  "preset": "godot-team",
  "default_role": "viewer"
}
```

不再需要把几十行 `allow` 抄进每个项目。`preset` 只接受字符串；未知预设会让整份策略失效并 **fail closed**（所有工具拒绝），不会静默退回“不限制”。

本仓库没有给源码目录强行塞一份策略；最小参考配置在 `tests/fixtures/g154-project/.agent/team_policy.json`（`default_role` 为 `viewer`）。真实游戏项目按上面的 JSON 启用，Workbench 里可以随时切到下面任一角色。

## 2. 八个角色

| 角色 | 职能 | 主要可见工具（allow） |
|---|---|---|
| `viewer` | 只读巡检：查场景、资源、日志和工程状态，不改任何东西 | `scene.query`、`workspace.read/search/symbols/diagnostics`、`resource.query/references/import_status`、`logs.query/file`、`editor.view`、`project.query`、`git.status/diff/log` |
| `orchestrator` | 编排：拆任务、派子代理、汇总验收；只读检查，不直接改工程 | `agent.*`、`task.*`，加上 viewer 的只读检查面与 `editor.open` |
| `scene` | 场景与关卡：节点树、场景保存、动画、瓦片、导航、物理和环境 | `scene.*`、`editor.open/save/undo/selection/view`、`animation.*`、`curve.mutate`、`tilemap.*`、`gridmap.*`、`navigation.*`、`physics.*`、`particles.*`、`world.*`、`audio.layout`、`material.query`、只读检查面 |
| `script` | 脚本与工程代码：读写补丁、脚本运行/格式化/重命名、工程配置与测试 | `workspace.*`、`script.*`、`editor.open/save/undo/selection/view`、`project.*`、`test.run`、`logs.*`、`git.*`、`engine.classdb`、`task.*`、`resource.query/import_status` |
| `resource` | 资源与资产：导入/保存/迁移、图像、网格、材质、主题、音频和本地化 | `resource.*`、`image.*`、`mesh.*`、`mesh_library.mutate`、`multimesh.mutate`、`material.*`、`theme.*`、`localization.*`、`audio.*`、`animation.*`、`curve.mutate`、`skeleton.mutate`、`particles.*`、只读检查面 |
| `ui` | 界面与交互：编辑器 UI 查询/操作、主题、Control 场景搭建和本地化 | `editor.ui_query/edit/act`、`editor.open/save/undo/selection/view`、`theme.*`、`localization.*`、`scene.create/mutate/query/save/open`、`resource.query/references/import_status`、只读检查面 |
| `qa` | 质量与运行：测试、日志、运行时控制/捕获、调试和只读核查 | `test.run`、`logs.*`、`runtime.*`、`debug.*`、`scene.query`、`resource.query/import_status`、只读检查面、`project.query`、`task.plan/status/verify/cleanup`、`git.status/diff/log` |
| `admin` | 完整项目权限：所有工具；仅用于管理员或受信会话 | `*` |

“只读检查面”指 `workspace.read/search/symbols/diagnostics`、`scene.query`、`resource.query/references/import_status`、`logs.query`、`editor.view` 这一组。

角色的 `deny` 仍优先于 `allow`；上面没有列出的工具就是默认拒绝。角色只控制工具可见性和执行入口，不是路径沙箱，也不替代能力位、确认门和 UndoRedo。

## 3. 合并与覆盖

预设和本地 `roles` 可以同时存在：

```json
{
  "version": 1,
  "preset": "godot-team",
  "default_role": "viewer",
  "roles": {
    "docs": {
      "description": "文档：只读检索文档与符号。",
      "allow": ["workspace.read", "workspace.search", "workspace.symbols"]
    },
    "scene": {
      "description": "只查场景，不改场景。",
      "allow": ["scene.query"],
      "deny": ["scene.mutate"]
    }
  }
}
```

规则：

- 同名角色**整条替换**预设角色（不是字段级合并），所以覆盖 `scene` 后它只保留本地写的 `allow/deny/description`；
- 新角色追加到预设角色之后；
- `default_role` 缺省时取合并后第一个角色（预设顺序从 `viewer` 开始）；
- 只写 `roles`、不写 `preset` 的旧策略完全兼容，行为与 G148 相同。

## 4. 与父/子代理的关系

- 子代理默认继承父会话角色；显式传 `roles` 时必须是父角色的子集（G150）。
- 子代理工具面仍然只保留 capability 以 `.read` 结尾的工具，所以 `scene/script/resource` 等角色在子代理里只暴露各自的只读子集；**写工具不会因子代理角色而放开**。
- 角色包让子代理能按职能拿到更精确的只读上下文（例如 `scene` 子代理只看场景/动画/导航，`qa` 子代理只看测试/日志/运行时），而不是所有子代理都拿同一份 36 个只读工具。
- 递归 spawn 已由 G233 放开一层（仅 `orchestrator` 子代理、仅只读、深度上限 2）；子代理写工具与预算原子共享池仍未做，边界见 G150/G152 与 [242-g233-subagent-tree.md](242-g233-subagent-tree.md)。

## 5. 验收

新增 `tests/g154_team_roles.py` + `tests/fixtures/g154-project`，两档真机：

- `pack`：纯预设，8 个角色、默认 viewer、每个角色的工具面/隐藏工具、`scene + qa` 多角色并集、Workbench 8 项角色选择器；**83 条 PASS / 0 FAIL**。
- `merge`：预设 + 自定义 `docs` 追加 + 同名 `scene` 覆盖，验证角色数 9、覆盖后 `scene` 只剩 `scene.query`、`docs` 只读、`script` 预设仍保留、`script + qa` 并集、Workbench 9 项；**88 条 PASS / 0 FAIL**。

回归：G148 67/0、G149 72/0、G150 17 请求 57/0、G6 69/0、G5/G7/G72 PASS；`tools/check.py` 仍 121 tools / 12 capabilities / 154 Python 文件；首次全量构建 `00:00:46.79`，证据里的 `build.txt` 是随后增量构建 `00:00:12.17`（`is up to date` + 收尾链接）。

## 6. 复现

```powershell
D:\Dev\Python315\python.exe tests\g154_team_roles.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe --keep

D:\Dev\Python315\python.exe tests\g148_team_policy.py --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe
D:\Dev\Python315\python.exe tests\g149_team_roles.py --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe
D:\Dev\Python315\python.exe tests\g150_subagents.py --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe
D:\Dev\Python315\python.exe tests\g6_workbench.py --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe
```

构建命令必须带 `module_agenthost_enabled=no`，否则旧 `modules/agenthost` 会与产品模块重复注册 `AgentHost`。
