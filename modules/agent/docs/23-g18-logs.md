# 23 · G18 编辑器日志域

> 状态：**已完成并真机验收**。新增 `logs.query` 一个产品工具；产品工具从 39 增至 **40 个 / 12 个能力位**。真机 `tests/g18_logs.py` **31 项 0 失败**，连续 3 次稳定；同构建 G1/G2/G3/G11/C6/G15/G16/G17 回归全绿。本文记录契约、实现取舍、验收证据与明确未覆盖项。

## 1. 目标与边界

G18 补的是“agent 自己刚做了什么、引擎刚才报了什么”的可观测性，不是把 v1 的 2 个日志过滤工具搬过来。

做：

- 读编辑器**当前进程**的日志尾部；
- 按 `info` / `warning` / `error` 过滤；
- 用 `since_seq` 增量轮询，只取上一次之后的新行；
- 限制返回行数并保留最新，明确告诉调用方是否还有更早匹配项；
- 把 ANSI 颜色码与控制字符清掉，保证外部 NDJSON 永远是合法 JSON。

不做：

- 读 `user://logs/godot.log` 或任意日志文件；
- 日志清空、轮转、实时订阅/stream；
- 多进程日志聚合；
- 结构化 error code、脚本 backtrace、线程 id、时间戳；
- 游戏进程日志（仍由 `runtime.run` 的捕获结果提供）。

范围依据：`script` 域在 v2 设计里刻意不反射调用任意 GDScript 方法，`editor_ui` 面宽且风险高；`logs` 是更小、收益明确的观测缺口。

## 2. 工具契约

机器可读来源：`specs/tools/logs.toml`；生成物：`engine/modules/agent/register_tools.cpp`。

### 2.1 `logs.query`

| 项 | 值 |
|---|---|
| capability / tier / thread | `editor.read` / T1 / main |
| 进程范围 | `editor_only=true`，游戏进程不可见 |
| 参数 | `lines` 1..2000（默认 200）、`level` `all|info|warning|error`（默认 `all`）、`since_seq` 0..1e9（默认 0） |
| 返回 | `source="engine"`、`capacity=2000`、`lines[{seq, level, text}]`、`matched`、`returned`、`truncated`、`total_lines`、`oldest_seq`、`next_seq`、`dropped` |
| 过滤 | 只保留 `seq > since_seq` 且级别匹配的项；返回其中**最新**的 `lines` 条 |
| 截断 | `truncated=true` 表示过滤后还有更早匹配项未返回，不是“日志环溢出” |
| 错误 | `invalid_params`（带 `param` + `expected`/`allowed` + `got`）、`precondition_failed`（日志采集未安装） |

口径细节：

- `since_seq` 是**排他**游标；下一次轮询直接传上次返回的 `next_seq`。
- `matched` 是过滤后的总匹配数；`returned` 是实际返回数；`total_lines` 是当前环里所有级别合计行数。
- `oldest_seq` 是环里最旧一行的序号；空环时等于 `next_seq`。
- `dropped` 是环溢出丢掉的累计行数，不是本次请求丢的行数。

## 3. 关键实现

### 3.1 `AgentLog : Logger`

`engine/modules/agent/logs/agent_log.h` / `agent_log.cpp` 实现 `AgentLog`，模块在 `MODULE_INITIALIZATION_LEVEL_SCENE` 时调用 `AgentLog::ensure_installed()`，内部用 `OS::add_logger()` 安装。

- 环形缓冲上限 2000 行；单行写入前截到最多 8192 个 `String` 字符；
- `seq` 从 0 单调递增，回绕不在实际运行时间尺度内；
- 超过上限时 `remove_at(0)` 丢最旧一行并累加 `dropped`；
- `query()` 在同一把 `Mutex` 下复制匹配结果，避免与日志线程竞争。

### 3.2 级别分类

| 入口 | 条件 | 级别 |
|---|---|---|
| `logv` | `p_err=false`（`print`） | `info` |
| `logv` | `p_err=true`（`printerr`） | `error` |
| `log_error` | `ErrorType == ERR_WARNING`（`push_warning`） | `warning` |
| `log_error` | `ERR_ERROR` / `ERR_SCRIPT` / `ERR_SHADER` 等 | `error` |

`log_error` 把 `error_type_string(type)`、detail、可选 `function (file:line)` 拼成一行后入环，并**不调用**默认 `Logger::log_error`，避免同一错误再产生一条 `at:` 行。级别由 `ErrorType` 决定，不靠文本包含猜测。

### 3.3 ANSI / 控制字符清洗

Godot 编辑器启动日志带 ANSI 转义（如 `\x1b[90m`）。`JSON::stringify` 不会转义这些 ESC 字节，直接返回会让外部 NDJSON 变成非法 JSON，Python 侧报：

```text
Invalid control character at ...
```

`_sanitize()` 在入环前处理：

1. 遇到 `ESC [` 时丢弃到 CSI 终止符（`0x40..0x7e`）为止；
2. 其余 C0 控制字符（`< 0x20`）与 `DEL`（`0x7f`）折叠为一个空格；
3. 连续空格不重复追加。

这是破坏性清洗：日志文本里的颜色码被移除，控制字符变空格。换来的是外部桥永远能解析。

### 3.4 查询语义

`query()` 先按 `seq > since_seq` 与 `level` 过滤，得到索引数组 `matched`；若匹配数超过 `lines`，从 `matched_count - lines` 开始取，因此保留的一定是最新行。`truncated` 只比较 `matched_count > returned`，与环是否溢出无关。

## 4. 夹具与真机测试

夹具：`tests/fixtures/g18-project/`

- `project.godot` 启用 `res://addons/g18_probe/plugin.cfg`；
- `addons/g18_probe/plugin.gd` 是 `@tool extends EditorPlugin`，`_enter_tree()` 依次发：
  - `print("G18_INFO_MARKER")`
  - `push_warning("G18_WARNING_MARKER")`
  - `printerr("G18_ERROR_MARKER")`

曾尝试 autoload 脚本发 marker，但 Godot 编辑器打开工程时不会实例化 autoload，标记不出现；该临时文件已删除，改用 EditorPlugin。

`tests/g18_logs.py` 把夹具复制到临时目录，用 `V2Engine` 起真编辑器，走真实外部 NDJSON 桥：

- 断言 40 工具、`logs.query` 可见；
- 最多等 5 秒，直到 `G18_ERROR_MARKER` 进入日志环，避免外部桥早于插件 `_enter_tree` 连接；
- 覆盖 `source`、`capacity=2000`、`total_lines>0`、三个 marker 都被采集、`returned<=matched`、`oldest_seq` 关系；
- 覆盖 `level=info` / `warning` / `error` 三个过滤及各自“只保留本级别”；
- 覆盖 `ERROR` 大小写不敏感；
- 覆盖 `lines=1` 截断、`truncated=true` 且保留最新一行；
- 覆盖 `since_seq=next_seq` 返回 0 行、`next_seq` 保持；
- 覆盖非法 level 返回 `invalid_params` 且带 `allowed`；
- 覆盖 `lines=0`、`since_seq=-1` 由 dispatcher 返回 `invalid_params`。

## 5. 验收证据

### 5.1 真机

| 项 | 结果 |
|---|---|
| `tests/g18_logs.py` | **31 passed / 0 failed**；日志 `%TEMP%\g18-logs-3.out` |
| 连续稳定性 | `%TEMP%\g18-logs-loop-1.out` / `loop-2` / `loop-3` 均 **31/0**，exit 0 |
| 构建 | `%TEMP%\g18-build-2.log`，`BUILD_EXIT=0`，18.28 s（增量；首轮全量约 75 s） |

### 5.2 同构建回归

| 组 | 结果 | 日志 |
|---|---|---|
| G1 | 83 PASS / 0 FAIL；工具面 42 / 只读 19 / 写档 34 / 危险 42 | `%TEMP%\g18-reg-g1.out` |
| G2 | 103 PASS / 0 FAIL；`product_tool_count=40` | `%TEMP%\g18-reg-g2-2.out` |
| G3 | 187 PASS / 0 FAIL；编辑器写档 33 / 只读 19 / 危险 33 | `%TEMP%\g18-reg-g3.out` |
| G11 | `G11_RESULT=PASS PASS=44 FAIL=0` | `%TEMP%\g18-reg-g11-2.out` |
| C6 | 3/3；只读 12 / 写档 17 / 危险 24，游戏面未因 `logs.query` 增加 | `%TEMP%\g18-reg-c6.out` |
| G15 | 113 PASS / 0 FAIL | `%TEMP%\g18-reg-g15.out` |
| G16 | 106 PASS / 0 FAIL | `%TEMP%\g18-reg-g16.out` |
| G17 | 112 PASS / 0 FAIL | `%TEMP%\g18-reg-g17.out` |

`tools/check.py`：`tool-contracts: OK (40 tools, 12 capabilities)`、`python syntax: OK (25 files)`、`checks: OK`。

### 5.3 回归过程说明

G2 与 G11 各有一次**启动期瞬态失败**：G2 首次 `%TEMP%\g18-reg-g2.out` 出现 `editor exit=4294967295` 且只跑到 51 checks；G11 首次 `%TEMP%\g18-reg-g11.out` 在 `initialize` 阶段 `ConnectionResetError`。两次都立即重跑通过（上面的 `-2` 日志），未复现、未根因定位，不作为 G18 行为证据，也不把首次失败算作通过。

## 6. 明确未覆盖

- 只采集当前进程内存日志，不读取 `user://logs/godot.log` 文件，不聚合多进程日志；
- 环上限 2000，溢出丢最旧；真机测试验证了 `capacity` / `dropped` 字段存在，但**没有构造 2000+ 行溢出的确定性用例**；
- 只有 `info` / `warning` / `error` 三档，不保留结构化 error code、script backtrace、线程 id、时间戳；
- 不提供清空日志工具，不提供实时订阅/stream；
- ANSI 清洗是破坏性处理：颜色码被移除，控制字符变空格；
- `logs.query` 是编辑器 only；游戏进程日志仍通过 `runtime.run` 返回。

## 7. 发布包

G18 功能提交 `0f3220b2e5c8` 后构建：

| 项 | 值 |
|---|---|
| 包 | `dist/godot-agent-v2-0f3220b2e5c8.zip` |
| 大小 | 75,175,365 bytes |
| 包 SHA-256 | `C2AA6B21F671689827B9D1FA028E74C58A8E3D8376509D7D16C72690F9070EC8` |
| 包内主程序 SHA-256 | `C6FB79CAA6B8ACF5471061E11C9FD3CC4D8B83A0943678E39A04AA62F42AADDA` |
| `--check --with-exe` | 11 项 PASS（40 工具，266 entries） |
| 包内 G18 | 31 PASS / 0 FAIL（`%TEMP%\g18-package-test-2.out`） |
| 包内 G17 / G16 / G15 | 112 / 106 / 113，均 0 FAIL（`%TEMP%\g18-package-g17.out` / `g16.out` / `g15.out`） |

验证路径说明：包先解到临时目录，但本机 Godot 的 `.console.exe` 包装器在 `%TEMP%` 下 `GetFileAttributesW()` 找不到同目录主程序（主程序哈希与构建树一致，直接运行主程序正常）；把包内 `bin` 复制到 `D:\godot-master\g18bin` 后 console 正常启动，上述包内测试都在该路径完成。这是本机临时目录/启动器的环境问题，不是包内容缺失；`--check` 的 `zip readable`、`single root`、`engine binary` 均为 PASS。

G17 包 `dist/godot-agent-v2-15fe847fc182.zip`（39 工具，SHA-256 `FC0930DFCCDD428E0EC00285BB07522BEC7E013AF6041B05338243E324C536D6`）保留为历史交付，不能当 G18 包使用。
