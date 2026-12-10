# G295 验收契约：让"做完了"有机器可查的定义

## 1. 问题：模型给自己判卷

G293 第三轮真实模型（`auto/deepseek-v4.1-flash`，64 步，art brief）跑出 5/9，剩下 4 条红全指向同一件事：

- brief 第 7 条白纸黑字写着 `register_command("playtest_state", ...)`，模型注册的却是 `breakout_state`；
- 它随后用自己的名字跑了 `playtest.run`，**自己的自测是绿的**；
- 外部 harness 按 brief 查 `playtest_state`，拿到 0 个命令值，`playtest_ok` / `playtest_state_registered` / `capture_written` / `capture_not_blank` 一起红。

这不是 brief 写得不够清楚，是**模型可以重新定义验收口径**。多写几句"必须叫这个名字"解决不了：它照着自己的口径自测，永远不会发现自己错了。

结论：验收要求必须有一部分是**机器可读、工具可查、收尾必查**的。

## 2. 契约文件

工程根放 `res://.agent/acceptance.json`，键都可选，但至少给一条规则：

| 键 | 类型 | 含义 | 违规级别 |
|---|---|---|---|
| `files` | `string[]` | 必须存在的工程内文件（相对 `res://`） | error |
| `main_scene` | `string` | 必须等于 `application/run/main_scene` | error |
| `commands` | `string[]` | 某个 `.gd` 必须出现 `register_command("<name>", ...)` | error |
| `source_regex` | `object[]` | `{file, pattern, why, severity?}`：路径 glob + 源码正则 + 人话理由；`severity` 默认 `error`，可为 `warn` | 按 severity |

`file` 的 glob：`*` 不跨目录、`**` 跨目录、`?` 单字符，其余字符按字面转义（契约里塞不进任意正则）。`ok` 只在没有 error 级违规时为真；**没有契约文件的工程一律视为通过**，不会拦住任何人。

契约由用户或 harness 写，`project.acceptance` 只读——判卷的和被评判的不能是同一个人。

## 3. 三个消费点

### 3.1 `project.acceptance`（工具，130 个里的第 130 个）

- `action=read`：回契约原文与路径；没有契约时回 `present=false` + 中文 hint（"按 brief 做，收尾前用 playtest.run 自测"）。
- `action=check`：跑与收尾门完全相同的静态检查，回 `ok / violations[] / errors / warnings / commands_required / commands_found`。每条违规带中文 `message` 和 `fix`，例如：

```
契约要求注册验收命令 "playtest_state"，但没有任何 .gd 调用 register_command("playtest_state", ...)
→ 修法：在游戏根脚本的 _ready 里注册这个命令（Engine.has_singleton("AgentHost") 时）。当前已注册：breakout_state, breakout_restart
```

已注册命令是从源码里扫出来的，所以"名字差一点"会直接暴露在 `fix` 里，而不是静默通过。

### 3.2 `playtest.run` 预检

在步骤校验之后、启动游戏之前：

- 契约声明了 `commands` 时，任何 `type=command` 步骤用了契约外的名字 → `invalid_params`，`data` 里给 `required_commands / requested_commands / unknown_commands` + 中文 `fix`。dry_run 同样拒绝。
- 报告尾部附 `contract_commands_missing`（游戏实际注册里缺哪些），**只做提示不判失败**：命令可能在 ready 之后一帧才注册，真正的判据仍是每一步的返回。

这一条直接堵住 G293 的洞：模型想用自己的 `breakout_state` 自测，第一次 `playtest.run` 就会被顶回来，并被告知该用哪个名字。

### 3.3 LLM 收尾门

模型给出最终文字回答（没有工具调用）时，`_finish_stream` 在落盘前跑一次契约检查（`config.acceptance_gate`，默认开）：

- 有 error 违规且 `acceptance_retries < max_acceptance_retries`（默认 2）：把模型这段回答作为 assistant 消息保留，追加一条**中文 user 消息**（"现在不能收尾：还有 N 项没过 … 第 1 条 … → 修法：…"），`status=retrying_acceptance`，继续跑。重试不占 `max_steps`（步数预算管的是工具轮）。
- 重试用尽仍红：正常结束，但 `status=done:acceptance_unmet`，并在回答末尾追加"（我没有把没做完的说成完成：本轮结束时验收契约仍未通过…）"+ 前 8 条 error。`state()` 暴露 `acceptance_ok / acceptance_retries / acceptance_unmet`。
- `summary_only`（步数预算耗尽的总结轮）与缓存命中不走这道门：那两条路径本来就不宣称"任务完成"。

系统提示补了一段：有契约就先 `read` 抄要求、`playtest.run` 会按契约预检、收尾前 `check`、命令名逐字照抄。

## 4. 实现位置

| 文件 | 内容 |
|---|---|
| `engine/modules/agent/project/acceptance.{h,cpp}` | 契约读取、glob→regex、`.gd` 扫描、`register_command` 提取、四类检查、中文违规行 |
| `engine/modules/agent/project/project_tools.cpp` | `tool_project_acceptance`（read/check，只读） |
| `engine/modules/agent/runtime/runtime_tools.cpp` | `playtest.run` 命令名预检 + 报告里的缺失提示 |
| `engine/modules/agent/llm/llm_agent.cpp` | 收尾门、`_acceptance_nudge`、`state()` 字段、系统提示 |
| `engine/modules/agent/llm/llm_protocol.{h,cpp}` | `acceptance_gate` / `max_acceptance_retries` 配置与 describe |
| `engine/modules/agent/agent_host.{h,cpp}` | `acceptance_report()`：给门的静态判定 |
| `engine/modules/agent/core/team_policy.cpp` | `project.acceptance` 进 shared 基线（23 个岗位都可达） |
| `specs/tools/project.toml` + `register_tools.cpp` | 规格与生成物（129 → 130 工具） |
| `tests/fixtures/g250-team-scopes/team_scopes_game.json` | 作用域快照重生成（130 可达） |

## 5. 测试

新增 `tests/g295_acceptance.py`（32 项全过），分两半：

- 工具侧（真引擎 + 真磁盘）：无契约读/检、坏契约三科违规齐报、fix 全中文、错名 `breakout_state` 被点名、改名后通过、`playtest.run` 预检在启动前拒绝（含 dry_run）、非法 action 回 `allowed`。
- 门侧（假 OpenAI SSE，模型永远只说一句"已完成"）：失败契约 → 2 次请求、第二条是中文 user nudge、`done:acceptance_unmet`、`acceptance_retries=1`、回答带"验收契约仍未通过"；满足契约 → 1 次请求、`acceptance_ok=1`、全程无 nudge；无契约 → 1 次请求、`acceptance_ok=-1`。

回归：G294 ergonomics 31/0、G294 truncation 9/0、G76 196/0、G292 16/0、G293 step budget 47/0、G83 schema 通过、`tools/check.py` OK（212 个 Python、team scopes 130 可达）。`g76`/`g292` 里写死的 129 已同步成 130。

## 6. 真实模型

同一模型（`auto/deepseek-v4.1-flash`）、同一 `--brief art`、同一 harness，64 步：

| 轮次 | 契约 | 工具调用 | 自测命令名 | 结果 |
|---|---|---|---|---|
| G294 run3 | 无 | 167 | `breakout_state` | 5/9 |
| G295 run1 | 开 | 99 | `playtest_state` | **14/14** |

这一轮 `ACCEPTANCE ok=-1`：64 步用满，收尾走 `summary_only` 总结轮，契约门没有被触发——模型是**读着契约做对的**（`project.acceptance` 调用 3 次：开工 read、收尾 check 两次），不是被门拦下来的。门的拦截路径由 `tests/g295_acceptance.py` 的假模型用例覆盖。

产物归档在 `tests/fixtures/g295-breakout-model/`（`--skip-model` 复验 14/14），截图与可读对话见 `docs/evidence/g295/`。外部重拍发现一个问题：删掉 `.godot` 后编辑器异步重导 PNG，游戏先启动会 `load()` 到空纹理，砖块全隐形而 HUD 仍显示 24——截图管线要等导入，这条也写进了证据 README。

## 7. 边界

- **静态检查不是行为验证**：契约能保证"命令注册了、文件在、主场景对、源码有该有的东西"，保证不了"球真的会反弹"。行为判据仍归 `playtest.run` + harness 的 14 条。
- 契约里的正则写得太死会逼模型迎合结构（例如必须叫 `BRICK_ROWS`）。G291 的砖块行列规则因此标成 `warn`：提示但不拦门，避免为了通过检查写出更差的代码。
- 门的重试是**同一轮对话内**的追加消息，不是新会话；用户看到的 ChatStore 里会留下模型那段"已完成"和随后被打回的违规清单，这是有意的证据。
- `max_acceptance_retries=0` 可关掉重试，只保留 `done:acceptance_unmet` 的诚实收尾；`acceptance_gate=false` 可整体关闭。
