# G163 工作模式：游戏开发 / 引擎开发 / 项目策略

G162 解决的是“能不能写、要不要确认”，G163 解决的是“这支团队今天是来做游戏，还是来改引擎”。

权限档仍然独立：只读 / 可写 / 危险 / 全权决定工具范围和审批；工作模式只决定团队角色、默认负责人、角色工具面和工作提示。两者可以任意组合，例如“引擎开发 + 全权”或“游戏开发 + 可写”。

## 1. 三种模式

| 模式 | 取值 | 团队 | 默认负责人 | 默认取向 |
|---|---|---|---|---|
| 游戏开发 | `game` | `godot-game-team`：系统策划、关卡策划、叙事策划、美术、音频、程序、测试 | `orchestrator`（制作人） | 玩法、关卡、叙事、美术、音频、验收；不主动改引擎源码 |
| 引擎开发 | `engine` | `godot-engine-team`：巡检员、引擎核心、渲染、物理、构建、模块、补丁文档 | `orchestrator`（编排者） | 读源码、复现、补丁/wrapper、编译、回归 |
| 项目策略 | `project` | 跟随 `.agent/team_policy.json` | 文件里的 `default_role` | 项目自己定义；没有策略文件时不启用角色白名单 |

启动时按项目策略推断初始模式：预设是 `godot-game-team` 就显示“游戏开发”，`godot-engine-team` 就显示“引擎开发”，其他或没有策略文件则显示“项目策略”。所以 G161 的游戏团队项目打开就是游戏模式，G155 的引擎团队项目打开就是引擎模式。

## 2. 运行时切换

- `TeamPolicy::apply_builtin_preset(name, error)`：把内存里的策略切换到内置预设，不改 `.agent/team_policy.json`，也不写项目目录。
- `AgentHost::set_work_mode(mode)`：校验模式；LLM 正在跑或有团队子代理仍在 `running` 时返回 `busy`，必须先取消或等完成；切换后把所有会话的角色重置为新模式的 `default_role`。
- `AgentHost::work_mode_state()`：返回 `mode`、中文 `label`、`description`、`preset`、`default_role`、`role_count`、`policy_loaded`、`policy_valid`、`policy_path`。
- `AgentHost::work_mode_prompt()`：返回当前模式的中文工作提示。

切到“项目策略”时会重新读取 `.agent/team_policy.json`；设置里的“重载项目策略”按钮也会切回项目模式，避免按钮看起来重载了文件、实际还在用内置预设。

模式只对当前编辑器进程生效，不写 `EditorSettings`，不会把某个项目的选择带到另一个项目。G164 起，用户选择会写入项目级 `ChatStore.project_preferences`，重启按保存值恢复；见 [172-g164-durable-team.md](172-g164-durable-team.md)。

## 3. Workbench

设置弹窗新增“工作模式（团队与职责）”下拉，三项全中文：

1. 游戏开发（玩法·关卡·叙事·美术·测试）
2. 引擎开发（源码·渲染·物理·构建·补丁）
3. 项目策略（跟随 `.agent/team_policy.json`）

对话页标题旁新增模式徽标，显示“游戏开发 / 引擎开发 / 项目策略”；顶栏状态行同时显示“在线 · 编辑器 · 当前模式”，切模式后立即更新。团队页的团队名、负责人、成员卡片和角色下拉随模式即时刷新；未派工时显示“团队待命 · 等待<负责人>派工”，不再出现与当前团队不符的旧提示。切换模式会把所有会话角色重置为新默认负责人，避免旧角色（例如游戏模式的 `designer`）在引擎预设里不存在。

## 4. 模式提示进入模型

只改 UI 标签不算模式。G163 把模式提示接进了三条真实路径：

- 父代理请求：`ContextBuilder` 使用 `system_prompt + work_mode_prompt()` 组装 system 消息，切换模式后下一轮请求立即带上新提示。
- 团队子任务：`llm_team_spawn` 在任务前加模式提示，成员知道当前是在做游戏还是改引擎。
- 子代理 system prompt：`prepare_subagent` 追加模式提示；全权档的子代理使用“全权开发子代理”提示，不再错误地声称“每次写入都要批准”。

游戏模式提示明确“不要主动修改 Godot 引擎源码”；引擎模式提示明确“先读源码和复现，再写补丁/wrapper，编译并跑回归”。

## 5. 真机验收

夹具 `tests/fixtures/g163-work-modes/` 带 `godot-game-team` 项目策略，驱动 `tests/g163_work_modes.py`，探针 `addons/g163_probe`。

- 61 项 PASS / 0 FAIL，1 次 mock 请求。
- 初始模式 `game`、预设 `godot-game-team`、默认 `orchestrator`、团队 7 名成员、负责人标签“制作人”。
- 切 `engine`：预设 `godot-engine-team`、9 个角色、团队 7 名成员、负责人“编排者”、当前会话角色重置为 `orchestrator`。
- `engine-core` 可见 `workspace.apply_patch`、`engine.build`，不可见 `audio.mutate`；游戏 `designer` 可见 `workspace.batch`，不可见 `engine.build`。
- Workbench 模式徽标、顶栏“引擎开发”、三项目下拉、角色下拉 9 项、团队页“引擎研发团队”和“等待编排者派工”全部通过。
- 设置弹窗选择“引擎开发”并确认后，宿主状态真的变成 `engine`。
- 切回“项目策略”后重新读到项目文件里的游戏团队。
- 父代理 mock 请求的 system 消息包含“当前工作模式：引擎开发”和“补丁”。

回归：G161 106/7、G162 33/2、G159 91/16、G157 53/2 全部 PASS。静态检查 123 tools / 12 capabilities / 160 Python 文件。

## 6. 边界

- 模式不自动提权。引擎开发模式默认仍是当前权限档；要编译/改源码，需要自己切到可写或全权。这样不会因为点了一个团队模式就悄悄放开写入。
- 模式在 G163 内只在当前进程生效，重启后按项目策略重新推断；G164 已改为把用户选择写入 `ChatStore.project_preferences`，重启恢复保存的模式，见 `docs/172`。
- 模式切换不会杀掉正在运行的子代理；它直接拒绝切换，避免成员角色在新预设里找不到。
- “项目策略”模式没有策略文件时等于不启用角色白名单，但仍受权限档和确认门约束。
- 全权档仍然可以覆盖角色工具面，但不会改变工作模式本身。

## 7. 代码位置

| 文件 | 改动 |
|---|---|
| `engine/modules/agent/core/team_policy.h/.cpp` | `apply_builtin_preset`，运行时切换内置预设 |
| `engine/modules/agent/agent_host.h/.cpp` | `work_mode`、`set_work_mode`、`work_mode_state`、`work_mode_prompt`；启动推断；切模式重置会话角色；运行中子代理拒绝；团队任务加模式提示 |
| `engine/modules/agent/llm/llm_agent.cpp` | 父代理 system prompt 拼接模式；子代理模式提示；全权子代理提示修正 |
| `engine/modules/agent/ui/agent_dock.h/.cpp` | `WorkMode` 下拉、模式徽标、设置保存/回显、项目策略重载切模式 |
| `tests/g163_work_modes.py` | G163 驱动与 mock 断言 |
| `tests/fixtures/g163-work-modes/` | 游戏策略夹具与探针 |
| `docs/evidence/g163/` | 构建、运行、回归证据与团队页截图 |
