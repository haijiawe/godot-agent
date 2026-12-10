# G157 引擎研发团队：负责人 + 只读成员，以及全中文 Workbench

> 目标：G155 的九个引擎角色此前只是“同一个会话换角色帽子”。G157 把 `orchestrator` 变成真正的负责人，把 `engine-core`、`renderer`、`physics`、`build`、`module`、`patch-docs` 等角色变成独立上下文、可并行派出的成员；同时把 Workbench 所有用户可见文案改成中文。

## 1. 团队模型

```text
父会话（orchestrator，负责人）
├─ agent.team(action="roster")   查看团队名、负责人、成员
├─ agent.team(action="spawn")    按 1..4 个 {role, task} 派出成员
├─ agent.team(action="status")   查看运行中/已完成成员
└─ agent.team(action="cancel")   child_id 为空时取消全部运行中成员
        │
        ├─ 成员 engine-core   独立 LlmAgent、独立上下文、只读工具面
        ├─ 成员 renderer      独立 LlmAgent、独立上下文、只读工具面
        └─ 成员 physics …     同一父会话下最多 4 个运行中
```

成员任务在进入 `LlmAgent` 前会包一层中文提示：

> 你是“引擎研发团队”的引擎核心（角色 id：engine-core）。这是一次只读专项任务：不要修改文件，不要执行写工具。请独立调查，给出结论、证据（文件/行/工具结果）和给负责人（编排者）的下一步建议。

成员只读是刻意约束：负责人负责最终修改、落盘和验收，避免多个成员并行写同一场景/资源产生冲突。当前没有给成员开放写权限。

## 2. 运行时接口

`AgentHost` 新增：

| 接口 | 作用 |
|---|---|
| `llm_team_roster(chat_id)` | 返回 `team_name`、`lead_role`、`member_count`、`members`、`note`、`children`、`summary`；负责人优先 `orchestrator`，成员排除负责人和 `admin` |
| `llm_team_spawn(chat_id, session_id, tasks, max_steps, timeout_ms)` | 校验 1..4 个 `{role, task}`，逐个启动独立只读成员；失败时取消已启动成员并返回 `failed_index` |
| `llm_team_status(chat_id)` | 当前直接复用 roster，附带 `children` |
| `llm_team_cancel(chat_id, child_id)` | 取消一个成员；`child_id` 为空时取消该父会话全部运行中成员 |

约束：

- 只有父会话角色包含 `orchestrator` 才能派成员；
- 成员角色必须存在于当前策略，不能是 `admin` 或 `orchestrator`；
- 每父会话最多 4 个 running，全局最多 16 条记录，沿用 G150；
- 父预算不足时沿用 G152 的 `budget_exhausted`；
- 启动失败会回滚；未配置模型时返回失败且不留下 running 子代理。

团队名映射：`godot-engine-team` → “引擎研发团队”，`godot-team` → “游戏制作团队”，其他预设回退到预设名或“项目团队”。

## 3. `agent.team` 工具

```toml
name = "agent.team"
capability = "editor.control"
tier = "T2"
dry_run = true
```

参数：

| 参数 | 类型 | 说明 |
|---|---|---|
| `action` | string enum | `roster` / `spawn` / `status` / `cancel`，默认 `status` |
| `tasks` | array | `spawn` 必填，1..4 个 `{role, task}` |
| `max_steps` | int 1..12 | 默认 4 |
| `timeout_ms` | int 5000..120000 | 默认 60000 |
| `child_id` | string | `cancel` 用；空表示取消全部运行中成员 |

`dry_run=true` 时：

- `spawn` 先读当前 roster 校验每个角色（存在、不是 `admin/orchestrator`），再只返回 `would_spawn`、`roles`、`max_steps`、`timeout_ms`、`read_only=true`，不启动 LLM；
- `cancel` 只返回 `would_cancel`，不取消任何成员。

## 4. 中文角色标签

`TeamPolicy::Role` 增加 `label`，`role_summary()` 与 `describe()` 输出；本地策略可选 `"label"` 覆盖。内置映射：

| id | 中文 |
|---|---|
| `viewer` | 巡检员 |
| `orchestrator` | 编排者 |
| `engine-core` | 引擎核心 |
| `renderer` | 渲染 |
| `physics` | 物理 |
| `build` | 构建 |
| `module` | 模块 |
| `patch-docs` | 补丁文档 |
| `scene` | 场景 |
| `script` | 脚本 |
| `resource` | 资源 |
| `ui` | 界面 |
| `qa` | 测试 |
| `docs` | 文档 |
| `admin` | 管理员 |
| `editor` | 编辑 |

Workbench 只显示 `label`，内部 id 继续用于策略匹配和工具参数。

## 5. Workbench 中文化

| 位置 | 改后 |
|---|---|
| 窗口标题 / 品牌 | 智能体 |
| 宿主状态 | 智能体宿主初始化中… / 在线 · 编辑器 |
| 阶段 | 空闲 / 生成中 / 已完成 / 失败 / 等待批准 |
| Tab | 对话、团队、审批、资源、任务、活动、问题、差异 |
| 角色 | 巡检员、编排者、引擎核心…；`允许 N / 拒绝 N` |
| 设置 | 接口地址、模型名、接口密钥、最大步数、上下文预算（词元） |
| 状态 | 成功 / 失败 / 运行中 / 完成 / 超时 / 已取消 |
| 输入区 | 回车发送 · 工具调用会以卡片形式留痕 |
| 对话头部 | 阶段徽标 + `上下文` + `原文`，去掉重复的“当前会话”标签，窄侧栏不再截断按钮 |
| 团队页 | 团队名、负责人、成员汇总 + **4×2 成员卡片**（负责人高亮，成员标“只读”）；空状态隐藏空列表与取消按钮，直接显示组队提示 |

Tab 只改 `set_tab_title()`，节点名仍是 `Chat/Agents/Approvals/...`，G6 的 `tabs_eight` 继续通过。G6 的 `agents_empty` 断言同步改为中文状态。

## 6. 验收

命令：

```powershell
D:\Dev\Python315\python.exe tests\g157_team_agents.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe --keep
```

结果：

- `G157_CHECKS=45`，`G157_RESULT=PASS`；`G157_MOCK_REQUESTS=2`；
- 覆盖：策略加载/中文标签、orchestrator 可见 `agent.team`、viewer 隐藏、roster 团队名/负责人/7 名成员、成员标签、只读提示、工具 roster、spawn dry-run（含非法角色预检）、cancel dry-run、5 个任务拒绝、admin 成员拒绝、无模型启动失败回滚、**mock 模型下 2 名成员真实启动并各自返回 `engine_core_report` / `renderer_report`、成员不进入 ChatStore**、8 个中文 Tab 标题、品牌/阶段/角色下拉中文、**团队页 8 张成员卡片（负责人 + 7 名成员）**；
- G155 45 项 REQUIRED / 129 PASS / 0 FAIL；
- G6 PASS；G154 pack 83 + merge 88 PASS；G148 PASS；G149 PASS；G150 17 请求 / 父 123 / 子 36 PASS；
- `tools/check.py`：123 tools / 12 capabilities / 156 Python 文件；
- 构建 `EXIT=0`。

headful 截图（真编辑器窗口）：

![中文对话页](evidence/g157/workbench-chat.png)

![中文团队页](evidence/g157/workbench-team.png)

## 7. 边界

- 成员只读，不能直接改源码/场景/资源；负责人汇总后统一修改。
- 团队是父会话内的临时成员，不是常驻进程；父会话结束/取消会传播取消。
- 成员不写入 ChatStore，不出现在左侧会话列表。
- 团队页是 4×2 成员卡片 + 子代理列表，不是可拖拽的组织架构图，也没有常驻成员状态点（成员状态在列表/详情里）。
- 内部角色 id、工具名、文件路径仍是英文契约；只有用户可见展示层中文化。

> G158 已把上述静态卡片升级为实时状态，并增加团队汇总报告；见 [166-g158-team-live-report.md](166-g158-team-live-report.md)。
