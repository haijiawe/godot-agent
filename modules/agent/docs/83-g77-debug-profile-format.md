# G77：工具面收尾（断点调试 / 逐帧性能 / 脚本格式化）

> 解决的问题：G76 把工具面推到 94 个后，仍有三条“用户能感知、但工具面没有入口”的边界：
> 编辑器断点/步进控制、运行中游戏的逐帧性能采样、GDScript 的保守格式化。G77 不新增
> 能力位，补 4 个工具，把产品工具面从 94 推到 **98**，并把 G76 的 85 项验收扩到 **103 项**。

## 1. 新增工具

| 工具 | 档位 / 能力位 | 作用 |
|---|---|---|
| `debug.state` | T1 / `editor.read` / editor-only | 读调试服务器 URI、当前会话是否 active、是否 breaked、是否 debuggable、远端 PID、当前栈文件/行、错误/警告计数 |
| `debug.control` | T3 / `editor.control` / editor-only / dry-run | `start`/`stop` 调试服务器；`breakpoints_set`/`breakpoints_clear` 设置或清除脚本断点；`continue`/`next`/`step`/`out`/`break` 控制活动会话 |
| `runtime.profile` | T1 / `runtime.read` | 聚合游戏端点最近 N 帧的 FPS、帧时间、内存、对象、draw call、物理与导航计数，返回 avg/min/max/last |
| `script.format` | T2 / `workspace.write` / dry-run + 确认门 | 规范化 GDScript 行尾空白、连续空行和文件末尾换行；提供预览、确认与写入失败逆序回滚 |

总数：**98 tools / 12 capabilities**；T1 38 / T2 40 / T3 20；editor 档位为只读 38、写 76、危险 98。

## 2. 实现要点

### 2.1 `debug.state/control`

- 直接使用引擎已有的 `EditorDebuggerNode` 与 `ScriptEditorDebugger`，不新造调试协议。
- `debug.control` 的 `start` 调 `EditorDebuggerNode::start(uri)`，默认 `tcp://127.0.0.1:6010`；
  `stop` 调 `stop(true)`。断点走 `set_breakpoints(path, lines)`，`clear` 传空数组，由引擎
  逐个关闭该路径的断点。
- `continue/next/step/out/break` 只在 `is_session_active()` 时下发；没有活动会话返回
  `no_session`，不会静默成功。
- `dry_run` 不启动/停止服务器、不改断点、不发步进命令，只返回将要执行的动作。
- 该工具只控制编辑器调试会话；启动游戏仍需 `runtime.run`，由调用方把
  `--remote-debug tcp://127.0.0.1:6010` 放进 `args`。

### 2.2 `runtime.profile`

- 游戏端点 `GameEndpoint::poll()` 每帧把 `_stats()` 压入长度上限 240 的环形历史；
  `runtime.profile` 只读这段历史，不在编辑器侧轮询、不阻塞游戏主线程。
- 返回 `samples/requested/capacity` 和 `metrics`；每个数值指标给 `avg/min/max/last`。
- 它是“游戏端点自己看到的逐帧统计”，不是引擎 Profiler 的完整采样器；不覆盖脚本函数级
  CPU 采样、GPU 计时或调试器消息流。

### 2.3 `script.format`

- 只做保守空白规范化：统一 `\r\n`/`\r` 为 `\n`、去行尾空格/制表符、连续空行压到最多 2 行、
  文件末尾保留一个换行。
- 含 `"""`/`'''` 的行以及三引号字符串内部的行原样保留，避免改字符串内容。
- 不做缩进重排、运算符空格、换行/括号风格或语法级格式化；没有可复用的 GDScript formatter
  时不假装做全量格式化。
- 写入前要求确认；多文件写入失败按逆序回滚已写文件。返回 `undo_recorded=false`，因为它
  直接改源文件而不是场景/资源撤销栈。

## 3. 真机验收

`tests/g76_tools.py` 在 G76 的 85 项上新增 18 项，最终 **103 项 0 失败**（`%TEMP%\g77-format.log`）：

- `debug.state`：调试器可用、初始无活动会话；
- `debug.control`：dry-run 不落断点、设置断点返回 `lines=[3]`、清除断点、真实启动
  `tcp://127.0.0.1:6021` 并回报 URI、再停止；
- `runtime.profile`：返回 `samples > 0`，`metrics.fps.avg > 0`；
- `script.format`：dry-run 报告变更但不改源文件、未确认返回 `confirmation_required`、确认后
  真写、行尾空白消失、4 连空行被压缩、文件末尾只有一个换行。

同构建回归：

| 测试 | 结果 |
|---|---|
| `tests/g1_smoke.py` | 83 passed / 0 failed（探针 100 工具：read 38 / write 77 / danger 100） |
| `tests/g2_smoke.py` | 103 passed / 0 failed |
| `tests/g3_smoke.py` | 187 passes / 0 fails（read 38 / write 76 / danger 76） |
| `tests/g64_fourteen_capabilities.py` | 43 passed / 0 failed |
| `tests/g65_unified_object.py` | 69 passed / 0 failed |
| `tests/c6_game.py` | 3/3（read-only 23 / write 41 / danger 50） |
| `tools/check.py` | 98 tools / 12 capabilities / 90 Python files，`checks: OK` |
| `tools/gen-tool-specs.py --check` | 生成物最新 |

构建：`platform=windows target=editor accesskit=no d3d12=no module_agenthost_enabled=no module_agent_enabled=yes -j6`，`EXIT=0`。

## 4. 边界与仍未做的事

- 自动验收只证明了“调试服务器启停、断点设置/清除、状态读取”；没有在 CI 里跑一个真实
  `--remote-debug` 游戏进程并在断点处停住。真实断点会话仍要手工用 `runtime.run` +
  `debug.state/control` 验证。
- `runtime.profile` 是端点帧历史，不是引擎 Profiler；没有函数级采样、GPU 计时或编辑器
  Profiler 面板数据。
- `script.format` 只做空白规范化，不是 `gdformat` 级格式化器；不重排缩进/运算符/换行。
- 真实平台安装包仍需要本机安装对应 Godot 版本的导出模板；`export.run` 在无模板时仍回
  `export_unavailable`，G77 没有改变这一点。
- Git 仍只做本地 status/diff/log/commit，不 push/PR。
- `project.create` 仍拒绝覆盖已有目录；没有 `overwrite` 参数。
