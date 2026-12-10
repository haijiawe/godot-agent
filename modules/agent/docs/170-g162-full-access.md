# G162 全权开发模式

> 状态：已实现、已真机验收。`--agent-full` 与 Workbench 权限下拉的“全权”档位。
> 目标：让父代理和子代理像真人开发者一样，直接调用全部工具、直接写入、直接使用引擎反射，
> 不再逐次点确认，也不再把角色工具白名单当成硬门槛。

## 1. 为什么需要第四档

G159/G160 的写模型是“默认只读 + 父代理授权 + 每次写人工/父代理批准”。这套模型适合
受控修改，但它把“像真人一样开发”切成了大量审批动作：写一个文件要批准、子代理写一个文件
要父代理批准、调用一个被标记为危险的引擎类要确认。用户明确要求直接放开，因此新增
**full** 档位，而不是继续给每个工具加例外。

full 是显式档位：`--agent-full`，或 Workbench 设置里的“全权（不确认；子代理同样全权）”。
它只影响当前编辑器进程，不写入项目配置，也不改变 read-only/write/danger 三档的既有语义。

## 2. 行为变化

| 位置 | read-only / write / danger | full |
|---|---|---|
| 能力位 | 按档位裁剪 | 12/12 全部能力 |
| 工具可见性 | 受档位和 `team_policy` 角色白名单约束 | 123/123 全部可见；`list_tools_for_roles` 直接返回全部 |
| 父代理写工具 | `requires_confirmation` 弹确认 | 跳过确认门，直接执行 |
| 子代理写工具 | 必须有 `write/write_tools/write_paths` 授权 | 跳过授权检查；`llm_team_spawn` 自动给每个成员 `write=true` |
| 子代理写审批 | `confirmation_required`，父代理/人工 `approve` | 不生成待批项，`writes_approved=0` 直接落盘 |
| 角色策略 | `team_policy` 拒绝非白名单工具/角色 | 执行和列表都跳过 `team_policy` |
| `engine.object` | 阻止危险类/危险单例/危险方法 | 三个黑名单函数直接放行；可 attach `OS` 等单例并调用 |
| `engine.call` | 拒绝 `free/queue_free` | 放行 `free/queue_free` |
| 团队报告 note | “写操作由负责人逐次批准” | “全权开发模式：成员可直接使用全部工具，不需要逐次批准” |

实现位置：

- `engine/modules/agent/agent_host.h`：`full_requested`、`is_full_access()`。
- `engine/modules/agent/agent_host.cpp`：CLI、`set_host_tier("full")`、`list_tools_for_roles`、
  `_call_tool_in_session`、`llm_subagent_spawn`、`llm_team_spawn`、`llm_team_report`。
- `engine/modules/agent/engine/engine_tools.cpp`：`_class_is_blocked`、`_singleton_is_attachable`、
  `_method_is_blocked` 的 `p_full_access` 分支，`engine.call` 的 `free/queue_free` 分支。
- `engine/modules/agent/ui/agent_dock.cpp`：第四档下拉项、回显、保存与中文提示。

## 3. 仍然存在的边界

full 不等于“任意 C++ 私有函数都能反射调用”：

- `ClassDB` 只暴露已绑定、可实例化的类；私有 C++ 方法与纯内部渲染器函数仍不可直接调用。
- `engine.object` attach 仍要求对象真实存在；`engine.call` 实例化仍要求 `can_instantiate`。
- 要“给引擎加功能”，仍走 `workspace.apply_patch` / `workspace.batch` 改模块源码，
  再用 `engine.build` 编译、`test.run` 验收；full 只去掉审批与策略，不替代构建。
- 团队仍有结构性资源上限（单批 4 人、16 条成员记录、成员不能是 `orchestrator/admin`），
  这是为了避免递归派发和上下文爆炸，不是工具权限。需要更大批次时应显式改代码和预算，
  不要把它误认为“还有审批”。

## 4. 真机验收

夹具：`tests/fixtures/g162-full-access/`，项目策略故意写 `godot-game-team`（受限角色包），
用 `--agent-full` 启动，证明 full 会绕过策略。

探针 `g162_probe` 共 **33 项 PASS / 0 FAIL**：

- 宿主档位 `full`、12 个能力位、123 个工具全部可见。
- `list_tools_for_roles(["designer"])` 仍返回 123 个工具；`designer` 能看到 `engine.build`、
  `script.run`（正常策略下这两个不在设计策划白名单）。
- `workspace.batch` 直接写入 `res://g162_parent.txt`，无确认、无待批。
- `engine.object` attach `OS`（正常黑名单会拒绝）并调用 `get_name`，返回非空。
- `llm_team_spawn` 派 1 名未声明 `write` 的系统策划成员：
  `read_only=false`、`write_enabled=true`；子代理用 mock 返回 `workspace_batch`，
  直接落盘 `res://g162_child.txt`；`writes_approved=0`，状态 `done`。
- Workbench `LLMTier` 下拉 4 项，第 4 项文案包含“全权”。

驱动：`tests/g162_full_access.py`，mock LLM 2 次请求。

回归：

- G161：106 项 PASS，7 次 mock 请求。
- G159：91 项 PASS，16 次 mock 请求。
- G157：53 项 PASS，2 次 mock 请求。
- 静态检查：123 tools / 12 capabilities / 159 Python 文件。
- 增量构建：`BUILD_EXIT=0`，约 1 分 56 秒（`module_agenthost_enabled=no module_agent_enabled=yes`）。

证据见 `docs/evidence/g162/`。

## 5. 用法

CLI：

```powershell
godot.windows.editor.x86_64.console.exe --editor --path <项目> --agent-full
```

Workbench：打开智能体设置 → 权限下拉选“全权（不确认；子代理同样全权）”。
切换后当前进程内已有会话会一起升级到 full；再次切回 read-only/write/danger 只降不升
（沿用 G159 的档位规则）。新进程默认仍是 read-only，避免无意识地把所有项目变成全权。

> G188 后续：交互式编辑器新进程默认 `write`（写操作仍需逐次批准），无头自动化和导出游戏仍默认只读；`--agent-read-only` 可显式恢复只读。见 `196-g188-zh-inspector-and-default-write.md`。
