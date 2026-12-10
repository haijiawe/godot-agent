# 256 · debug 变量层：locals、members、globals 与表达式求值

> 状态：已实现并真机验收。工具面仍为 **121 个 / 12 个能力位 / T1 38 / T2 54 / T3 29**；本轮只扩展现有 `debug.state` / `debug.control`，不新增第 122 个工具。

断点停住之后，原来只能看到当前脚本和行号，看不到栈上的变量，也不能让游戏进程求值。G259 把变量读取和表达式求值接进同一个调试器入口：`debug.control` 负责发异步请求，`debug.state include_variables=true` 负责读回结果。

## 1. 接口

| 工具 | 参数 | 行为 |
|---|---|---|
| `debug.state` | `include_variables`（bool，默认 false） | 读取当前 debugger 会话的变量快照，结果放在 `variables` 数组，`variables_count` 为数量；`stack_ready` 表示栈信息已就绪 |
| `debug.control` | `action=variables`、`frame`（int，默认 -1） | 向远端请求当前栈帧的 locals / members / globals；立即返回 `requested=true`、`pending=true` |
| `debug.control` | `action=evaluate`、`expression`、`frame` | 在断点栈帧上求值一个表达式；结果以 `Evaluated/` 变量进入同一份快照 |
| `debug.control` | `action=watch`、`expressions`（最多 16 条）、`frame` | 一次请求多条表达式；重复调用即为 watch 刷新 |

`debug.state` 的 `variables` 元素包含 `name`、`scope`（`locals` / `members` / `globals` / `evaluated` / `unknown`）、`type`、`declared_type`、`value`、`hint`。`value` 是字符串预览，超过 512 字符会截断；一次最多返回 512 条，达到上限时 `variables_capped=true`。

## 2. 异步语义

Godot 调试器的 `get_stack_frame_vars` 和 `evaluate` 都是请求/回包模型，单次工具调用不能安全阻塞等远端。因此：

1. `debug.control action=variables` 只发请求，返回 `pending=true`。
2. 调用方先轮询 `debug.state` 到 `breaked=true` 且 `stack_ready=true`。实测 `breaked` 会早于栈信息到达，只看 `breaked` 可能读到空的 `file/line`。
3. 调用 `debug.state include_variables=true`，直到 `variables_count` 出现或目标变量出现。
4. `action=evaluate` / `action=watch` 同理；求值结果以 `scope=evaluated` 出现在下一次快照里。

`frame=-1` 表示使用当前选中的栈帧；显式传 `0` 表示栈顶。未暂停、无会话、非法帧、空表达式都会在发请求前拒绝。

## 3. 实现位置

- `engine/modules/agent/debug/debug_tools.cpp`
  - `debug.state` 增加 `stack_ready`、`stack_frame`、`variables`、`variables_count`、`variables_capped`，并支持 `include_variables`。
  - 新增 `_append_debugger_variables()`：递归遍历 `ScriptEditorDebugger` 下的所有 `EditorDebuggerInspector`，从 `EditorDebuggerRemoteObjects::prop_list` / `get_variant()` 读变量。
  - **关键点**：栈变量和表达式求值分别存在两个 `EditorDebuggerInspector` 实例中。只读第一个会看到 locals，但永远看不到 `Evaluated/`；这里按节点树聚合两个 inspector，并用 `scope/name` 去重。
  - `debug.control` 增加 `variables` / `evaluate` / `watch` 三个异步 action，复用 `request_stack_dump()` 与 `request_remote_evaluate()`。
- `specs/tools/debug.toml`：`debug.state.include_variables`；`debug.control.expression/expressions/frame` 与新 action 的 summary。
- `engine/modules/agent/register_tools.cpp`：由 `tools/gen-tool-specs.py` 重新生成，仍为 121 工具。
- 夹具：`tests/fixtures/g259-project/g259_debug.gd/.tscn`，在 `_break_here()` 的 `local_sum` 行停住，局部变量 `local_alpha=7`、`local_beta="hello"`。
- 验收：`tests/g259_debug_variables.py`，通过 `runtime.run` 传 `--debug --remote-debug tcp://127.0.0.1:6031 -b res://g259_debug.gd:12` 起真实游戏进程。

## 4. 验收

构建：`D:\godot-master\godot-master` 下 `module_agent_enabled=yes`，`BUILD_EXIT=0`，耗时 1 分 24 秒。

| 检查 | 结果 |
|---|---|
| `tools/check.py` | 121 tools / 12 capabilities；23 roles、121 reachable、57 bundles；snapshot OK |
| `tests/g259_debug_variables.py` | 25 / 0 |
| `tests/g76_tools.py`（既有工具面回归） | 167 / 0 |

G259 覆盖：调试服务器启动、真实游戏 `--remote-debug` 连接、断点停在夹具第 12 行、`stack_ready` 门、locals 读取（int/string/scope）、默认不返回变量、`variables_capped=false`、variables dry-run、非法帧、空表达式、单表达式 `local_alpha * 6 = 42`、多表达式 watch（`hello` / `8`）、continue 后离开断点、未暂停时拒绝 variables 请求。

证据：`docs/evidence/g259/debug-variables.txt`。

## 5. 未覆盖

- 不实现持续 watch 面板；watch 是“一次请求多条表达式 + 轮询快照”，没有常驻订阅。
- 不做变量编辑、对象属性展开或远程对象选择；只读当前栈帧的预览值。
- 不覆盖条件断点、日志断点、异常断点；这些仍走 Godot 编辑器原生命令行或后续工具。
- `value` 是 `String(Variant)` 预览，复杂对象/数组会被截断，不能当作完整序列化值使用。
