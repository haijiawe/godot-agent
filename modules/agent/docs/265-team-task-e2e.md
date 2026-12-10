# 265 — G269：团队任务端到端验收

> 状态：**已实现并通过 45 项真机断言**。真实编辑器、真实工具分发、真实团队审批、真实文件落盘和真实游戏进程都参与；模型侧使用 mock OpenAI-compatible SSE，只替换“模型怎么想”，不替换“系统怎么做”。
> 这轮验收的是 **Agent 系统的任务闭环**，不是继续补游戏引擎 API。

## 1. 验收目标

让一个团队完成一条最小但完整的游戏研发任务：

```text
用户目标
  → orchestrator 拆任务、派 godot / qa
  → godot 写 4 个文件（审批后落盘）
  → qa 启动游戏进程验收（审批后执行）
  → 负责人独立复验
  → 团队报告
```

验收不采信子代理的“我完成了”。最终判断由负责人探针自己做：读文件、加载场景、启动独立游戏进程、执行命令、回读金币/HUD/节点状态。

## 2. 任务与产物

夹具工程：`tests/fixtures/g269-team-task/`

| 文件 | 内容 |
| --- | --- |
| `project.godot` | 最小 Godot 工程，注册 `G269Probe` 插件 |
| `main.tscn` | 占位主场景，避免首次扫描空工程 |
| `.agent/team_policy.json` | `godot-game-team` 策略，默认负责人 `orchestrator` |
| `addons/g269_probe/plugin.gd` | 验收探针；只在测试工程内运行 |

探针以 `orchestrator` 身份通过真实 `agent.team` 工具执行：

```text
catalog → spawn godot → approve → spawn qa → approve → report
```

`godot` 岗位通过 `workspace.batch` 一次写入 4 个文件，分别是 `main.tscn`、`main.gd`、`player.gd`、`coin.gd`，写作用域限定 `res://vertical/`。

`qa` 岗位通过 `playtest.run` 启动独立游戏进程：加载 `res://vertical/main.tscn`，等 `G269_READY`，执行金币拾取命令，断言 `coins=1`、HUD 文本、金币节点消失。

负责人最后自己用 `playtest.run` 启动独立游戏进程，执行 `g269_collect` / `g269_state`，独立断言同一组行为。

## 3. 角色与授权

| 角色 | 授权 | 实际动作 |
| --- | --- | --- |
| `orchestrator` | 团队负责人；可派工、审批、读状态 | 派 `godot`、`qa`，逐次批准写入，最后汇总 |
| `godot` | `write=true`；`write_tools=["workspace.batch"]`；`write_paths=["res://vertical/"]` | 一次写 4 个文件，等负责人批准后落盘 |
| `qa` | `write=true`；`write_tools=["playtest.run"]`；`write_paths=["res://vertical/"]` | 启动独立游戏进程，等负责人批准后执行 |

`agent.team` 的 `catalog` 只返回岗位名、标签和描述，不返回 22 份完整 allow 列表，避免把上下文撑爆。子代理只组装本岗位 allow 的 schema；`tool_schema_count` 可以逐角色核对。

## 4. 发现并修复的工具边界问题

第一版让 `qa` 用 `playtest.run`，`agent.team spawn` 直接返回：

```text
policy_denied: child scope only accepts write tools
```

原因是 `AgentHost::_is_write_tool()` 只承认：

```text
workspace.write
scene.write
resource.write
git.write
editor.control
```

`playtest.run` 的能力位是 `runtime.control`，因此即使它被显式放进 `write_tools`，也会被当成“非写工具”拒绝。这与 `docs/169` 的说明不一致：测试/美术成员要真正执行游戏或截图，制作人应该能把 `runtime.run`、`runtime.capture`、`playtest.run` 放进写工具白名单。

为了先确认审批链本身，曾临时把 `qa` 换成 `test.run`；它归 `editor.control`，可以进入写白名单。但编辑器进程对刚写入脚本的缓存使这条路径不适合作为最终验收，因此没有停留在临时方案。

修复：`engine/modules/agent/agent_host.cpp` 的 `_is_write_tool()` 增加 `runtime.control`。这样：

- `playtest.run`、`runtime.run`、`runtime.capture` 等有副作用的运行时工具可以进入子代理写白名单；
- 仍然要过角色 allow、任务 `write_tools`、路径范围和逐次审批；
- `runtime.read` 仍是只读，不会被误判为写。

这不是放宽确认门，而是把“有副作用的运行时工具”归到正确的写工具类别。

## 5. 验收结果

```text
G269_CHECKS=45
G269_FAILURES=0
G269_RESULT=PASS
G269_MOCK_REQUESTS=4
```

45 项覆盖：

- 团队策略加载、23 岗位、默认 `orchestrator`；
- 会话、聊天、成员目录、mock 模型端点；
- `godot` 子代理启动、写入开关、审批、待审工具、真实落盘；
- 4 个文件存在，`main.tscn` 可加载、可实例化，包含 Player/Coin/HUD；
- `qa` 子代理启动、审批、`playtest.run` 待审与成功；
- 负责人独立 `playtest.run`：启动成功、步骤全过、`coins=1`、HUD 更新、金币节点消失；
- 团队报告包含两名成员。

回归：

| 测试 | 结果 |
| --- | --- |
| `tests/g269_team_task.py` | **45 / 0** |
| `tests/g159_write_team.py` | **91 / 0** |
| `tests/g167_team_writes.py` | **190 / 0** |
| `tests/g161_game_team.py` | **250 / 0** |
| `tools/check.py` | OK：122 tools / 23 岗位 / 192 个 Python 文件 |

## 6. 边界

- **模型是 mock**：验收证明工具、审批、落盘、场景、游戏进程是真的，不证明真实 LLM 能自己写出这套任务。真实模型闭环仍需单独跑。
- **单任务、成功路径**：G269 本身只覆盖成功路径；拒绝审批、超时、取消、只读越权、路径逃逸、批量后段失败和并行派工已由 [266-team-edge-scenarios.md](266-team-edge-scenarios.md)（G270）补测。
- **`--agent-allow-danger`**：探针用危险档启动，`playtest.run` 才可见；普通权限模式下的审批语义没有在这条用例里复验。
- **`test.run` 的编辑器进程缓存**：在编辑器进程里加载刚写入的脚本可能读到旧缓存；这条用例最终让 `qa` 用 `playtest.run` 启动独立进程，避免把缓存问题当成产品行为。
- **不是引擎功能表**：G269 不新增引擎 API，也不证明 WebRTC、C# 导出等剩余引擎缺口已关闭。

## 7. 文件

| 文件 | 作用 |
| --- | --- |
| `tests/g269_team_task.py` | 端到端驱动：mock SSE、夹具复制、编辑器启动、检查与清理 |
| `tests/fixtures/g269-team-task/project.godot` | 最小工程 |
| `tests/fixtures/g269-team-task/main.tscn` | 占位主场景 |
| `tests/fixtures/g269-team-task/.agent/team_policy.json` | 团队策略 |
| `tests/fixtures/g269-team-task/addons/g269_probe/plugin.gd` | 探针：派工、审批、回读、独立试玩 |
| `engine/modules/agent/agent_host.cpp` | `_is_write_tool()` 接受 `runtime.control` |

证据：[g269.txt](evidence/g269/g269.txt)、[editor.txt](evidence/g269/editor.txt)、[check.txt](evidence/g269/check.txt)
