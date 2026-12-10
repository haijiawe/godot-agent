# G19 脚本执行与日志文件尾部

> 状态：**已完成并真机验收**。新增 `script.run` 与 `logs.file` 两个产品工具；产品工具从 40 增至 **42 个 / 12 个能力位**。真机 `tests/g19_script.py` **38 项 0 失败**，连续 2 次稳定；同构建 G1/G2/G3/G11/C6/G15/G16/G17/G18 回归全绿。本文记录契约、实现取舍、验收证据与明确未覆盖项。
>
> **G253 后续变更**：`logs.file` 已并入 `logs.query source=file`，不再有独立入口；本文保留 G19 当时的契约与证据。

## 1. 范围与取舍

G18 的 `logs.query` 只读进程内环形缓冲。真实排障还需要两件事：看引擎落盘日志的尾部，以及把一段项目内 GDScript 跑起来验证行为。G19 因此补两个高层入口，而不是照搬 v1 的完整脚本域：

| 工具 | 能力位 / 档 | 用途 | 不做 |
|---|---|---|---|
| `logs.file` | `editor.read` / T1 / editor-only | 读 `user://logs/godot.log` 末尾 8 MiB，可按子串过滤 | 不开放任意路径；不写文件；不做实时订阅 |
| `script.run` | `editor.control` / T3 / editor-only | 实例化 `res://` 下的 `.gd`，调用一个方法并收集本次日志 | 不创建/修改脚本；不做语法检查；不保证脚本内部改动的撤销 |

`script.run` 复用已有 `editor.control` 能力位，不新增第 13 个能力位，因此能力位计数与全部“12 个能力位”的口径不变；语义上 `editor.control` 现在同时承载编辑器控制与进程内脚本执行，风险档为 T3，只有 `--agent-allow-danger` 会话可见。

## 2. 契约

### 2.1 `logs.file`

| 参数 | 类型 | 必填 | 默认 | 约束 |
|---|---|---|---|---|
| `lines` | int | 否 | 200 | 1..2000 |
| `contains` | string | 否 | `""` | 大小写不敏感子串过滤 |

返回：

| 字段 | 说明 |
|---|---|
| `source` | 固定 `"file"` |
| `path` | 固定 `"user://logs/godot.log"` |
| `exists` | 文件是否存在；不存在不是错误 |
| `size` | 文件总字节数 |
| `lines` | 过滤后的末尾 N 行，已去 `\r`、已清洗 ANSI/C0 |
| `matched` | 过滤后总行数 |
| `returned` | 本次返回行数 |
| `truncated` | `matched > returned` |
| `tail_bytes` | 固定 `8 * 1024 * 1024` |

只读固定路径 `OS::get_user_data_dir()/logs/godot.log`，不接受用户给的路径，因此不经过路径沙箱；文件不存在时返回成功并带 `exists=false` 与空 `lines`。

### 2.2 `script.run`

| 参数 | 类型 | 必填 | 默认 | 约束 |
|---|---|---|---|---|
| `path` | string | 是 | — | `res://` 下、扩展名 `.gd` |
| `method` | string | 否 | `"run"` | 非空 |
| `args` | array | 否 | `[]` | 按顺序传给方法 |

返回：

| 字段 | 说明 |
|---|---|
| `path` | 解析后的逻辑路径 |
| `method` | 实际调用的方法 |
| `ok` | 固定 `true` |
| `result` | 方法返回值（经 JSON 归一化） |
| `logs` | 本次调用期间新增的日志 `{level,text}` |
| `truncated` | 日志是否超过 2000 行上限 |
| `ms` | 调用耗时 |

失败统一 `precondition_failed`，`data` 带 `path`、`phase`（`load` / `instantiate` / `call`）、`detail`、`logs`、`truncated`、`ms`。路径逃逸、扩展名错误、缺少必填参数走 `invalid_params`；文件不存在走 `not_found`。

## 3. 实现要点

### 3.1 日志文件尾部

`engine/modules/agent/logs/log_tools.cpp` 的 `tool_logs_file`：

1. `FileAccess::open` 固定 `user://logs/godot.log`；打不开按 `exists=false` 成功返回。
2. 最多读末尾 8 MiB；从中间截断时丢弃第一段不完整行。
3. 按 `\n` 拆行，去尾部 `\r`，跳过空行。
4. 每行复用 `AgentLog::sanitize_text`，与 G18 内存日志同一套 ANSI CSI / C0 清洗，保证外部 NDJSON 合法。
5. `contains` 用 `to_lower()` 做大小写不敏感子串匹配，先过滤再取末尾 `lines` 条。

### 3.2 脚本执行

`engine/modules/agent/script/script_tools.cpp` 的 `tool_script_run`：

1. `p_ctx.host->get_path_sandbox().resolve(input)` 解析，只接受 `res://` 下 `.gd`。
2. `ResourceLoader::load(..., "Script", CACHE_MODE_IGNORE)`，避开 G18 之前记录过的 ResourceLoader 缓存不按 mtime 失效问题。
3. 检查 `script.is_null()`、`is_script_valid()`、`is_abstract()`；抽象类直接 `precondition_failed`。
4. `script->callp(StringName("new"), nullptr, 0, ...)` 实例化；检查返回值是 `Object*` 且实现目标方法。
5. 参数数组转成 `const Variant*` 指针数组后 `object->callp(...)`。
6. 运行前取 `AgentLog::query(1, "all", 0)` 的 `next_seq`，游标取 `next_seq - 1`（最后一条已存在日志的序号），运行后 `query(2000, "all", cursor)` 收集新增日志。
7. 实例释放沿用 v1 语义：RefCounted 不 `memdelete`；方法返回自身时不删；其它 Object `memdelete`。

`script.run` 是 T3 原语：脚本内部可以绕过 `UndoRedo` 直接改场景/资源，工具本身不提供撤销保证。需要可撤销的编辑仍走 `scene.mutate` / `resource.mutate` / `material.mutate` 等高层工具。

## 4. 真机验收

`tests/g19_script.py` 使用 `tests/fixtures/g19-project`：EditorPlugin 在 `_enter_tree` 写 `user://logs/godot.log`，内容包含普通行、ANSI 彩色行、CRLF 行和尾标记；同工程带一个可实例化的 `g19_script.gd` 与一个解析错误的 `g19_broken.gd`。

| 组 | 断言 |
|---|---|
| 工具面 | `logs.file`、`script.run` 可见；42 个工具 |
| 文件尾部 | `source=file`、固定路径、`exists`、四行内容、ANSI 已清洗、`\r` 已去、`returned` 与数组一致 |
| 过滤/截断 | `contains` 大小写不敏感命中 1 行；无命中 0 行；`lines=1` 只回最新行且 `truncated=true` |
| 参数边界 | `lines=0` / `lines=2001` 均为 `invalid_params` |
| 脚本成功 | `run(2,3)` 返回 `{"sum":5,"tag":"G19"}`；`logs` 捕获 `G19_SCRIPT_MARKER a=2 b=3` |
| 自定义方法 | `method="ping"` 返回 `"pong"` |
| 失败路径 | 缺方法 `precondition_failed` + `phase=call`；解析错误 `phase=load`；非 `.gd` `invalid_params`；不存在 `not_found`；路径逃逸拒绝；缺 `path` `invalid_params` |

结果：**38 passed / 0 failed**，连续 3 次（含包内二进制）。日志：`%TEMP%\g19-test-3.out`、`%TEMP%\g19-reg-g19_script-2.out`、`%TEMP%\g19-package-g19_script.out`。

同构建回归：

| 测试 | 结果 | 日志 |
|---|---|---|
| G1 | 83 PASS / 0；默认 44 / 只读 20 / 写档 35 / 危险 44 | `%TEMP%\g19-reg-g1_smoke.out` |
| G2 | 103 PASS / 0；`product_tool_count=42` | `%TEMP%\g19-reg-g2_smoke.out` |
| G3 | 187 PASS / 0；写档 34 / 只读 20 / 危险 34 | `%TEMP%\g19-reg-g3-2.out` |
| C6 | 3/3；只读 12 / 写档 17 / 危险 24（两个新工具都 editor-only） | `%TEMP%\g19-reg-c6_game.out` |
| G11 | 44 PASS / 0 | `%TEMP%\g19-reg-g11_workflow.out` |
| G15 | 113 PASS / 0 | `%TEMP%\g19-reg-g15_tilemap-2.out` |
| G16 | 106 PASS / 0 | `%TEMP%\g19-reg-g16_audio-2.out` |
| G17 | 112 PASS / 0 | `%TEMP%\g19-reg-g17_material-2.out` |
| G18 | 31 PASS / 0 | `%TEMP%\g19-reg-g18_logs.out` |

无引擎校验：`python tools/check.py` → `tool-contracts: OK (42 tools, 12 capabilities)`、`python syntax: OK (26 files)`、`checks: OK`。

## 5. 发布包

功能提交 `040953a62116` 后生成 `dist/godot-agent-v2-040953a62116.zip`：

| 项 | 值 |
|---|---|
| 大小 | 75,192,023 bytes |
| SHA-256 | `904C0966F61E559CF452A2401E265372127FC7CF95A8340A377400F30FCB8BF5` |
| 包内主程序 SHA-256 | `60321B4670DDD68B90275B944845012FC4B4C0C81173DD1F3755CBD8AE0F9491` |
| 工具数 | 42 |
| 条目数 | 276 |
| `--check --with-exe` | 11 项 PASS |

包内二进制从 `D:\godot-master\g19bin\godot-agent-v2\bin\` 运行（沿用 G18 的结论：本机 `%TEMP%` 下 Godot `.console.exe` 包装器会找不到同目录主程序，见 `docs/23` §7）：

| 测试 | 结果 | 日志 |
|---|---|---|
| G19 | 38 PASS / 0 | `%TEMP%\g19-package-g19_script.out` |
| G18 | 31 PASS / 0 | `%TEMP%\g19-package-g18_logs.out` |
| G17 | 112 PASS / 0 | `%TEMP%\g19-package-g17_material.out` |

## 6. 明确未覆盖

- `script.run` 不创建/修改脚本，不做语法检查；写脚本仍走 `workspace.apply_patch`，检查走 `workspace.diagnostics`。
- 不提供实时日志订阅、日志清空、多进程日志聚合；`logs.file` 只读单文件尾部。
- `logs.file` 只读固定 `user://logs/godot.log`，不读 `--log-file` 指定的其它路径。
- 脚本内部改动不进入 `UndoRedo`；这是 T3 原语的边界，不是缺陷。
- `script.run` 目前只调用一个方法，不做多步脚本会话或返回值句柄化。
