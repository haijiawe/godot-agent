<!--
dir
purpose: 脚本工具：创建/精确修改 GDScript 文件，并在引擎进程内运行测试脚本
owner: engine
layer: 3
depends: [protocol, handle, dispatch]
forbidden: [io]
-->
# engine/modules/agenthost/tools/builtin/script/ — 脚本工具

三个工具，一条链：**先落盘、再改文、最后当场跑**。

| 工具 | 能力位 | 干什么 |
|---|---|---|
| `script.create` | `fs.write` | 新建 `res://` 下的 `.gd`；已存在时默认拒绝，`overwrite=true` 才覆盖（要确认） |
| `script.patch` | `fs.write` | 按**原文精确替换**改已有 `.gd`；默认要求 `old` 全文恰好匹配一次 |
| `script.test_run` | `engine.script` | 在**当前引擎进程**里加载脚本、`new()` 出来、调 `run()`，收回返回值与输出行 |

`create` / `patch` 只改工程文件、不执行代码，所以走写档；`test_run` 执行任意代码，
只在危险档（`--agent-allow-danger`）可见。三个都 `undo = false`：脚本文件不进撤销栈，
恢复只能靠版本控制；`test_run` 改了别的状态也不承诺回滚。

| 文件 | 内容 |
|---|---|
| `script_tools.h` | 注册入口声明 `register_script_tools(ToolRegistry &)`；只前向声明 `ToolRegistry`，不 include dispatch 头 |
| `script_tools.cpp` | 三个工具的实现：路径校验、create/patch 的读写与回读核对、test_run 的加载/实例化/调用三段相位、日志 sink、`kScriptTools[]` 表与注册函数 |
| `README.md` | 本文件 |

## create / patch 的契约

路径规则与 `test_run` 共用一套：只接受 `res://`、后缀 `.gd`（大小写不敏感）、
不接受 `user://` / 绝对路径 / `..` 穿越。`create` 要求父目录已存在（本工具不建目录）。

`create`：

- 新文件直接写；`overwrite=false`（默认）时已存在回 `-32014 conflict`
  （`data.reason=already_exists`），让调用方明确选"改"还是"覆盖"。
- `overwrite=true` 时覆盖要确认（`-32012`，`data.confirm_request`），与 `fs.write`
  同一套确认门；`dry_run` 不落盘、也不触发确认门。
- 返回 `path` / `created` / `overwritten` / `bytes_written` / `sha256`；
  `dry_run` 额外给 `would_write_bytes`。

`patch`：

- `old` 必须非空；默认全文**恰好出现一次**才改。0 次回 `-32011`（`data.count=0`），
  多次回 `-32014`（`data.count=N`）；`replace_all=true` 才替换全部。
- `old` 等于整份文件时拒绝（`-32014`，`whole_file_replace`）：整文替换走
  `fs.write` / `script.create(overwrite=true)`，那两条有确认门，不能拿 patch 绕过。
- 不做确认门：唯一匹配就是"改哪一段"的证明，`dry_run` 能先预演。
- 文件必须是合法 UTF-8；写后回读逐字核对，并返回替换前后的 SHA-256。
- 不解析语法：写坏了用 `script.test_run` 的 `load` 相位看原始解析错误。

## test_run 的契约（写进工具 description，也是测试断言的依据）

脚本必须能被 `new()` 实例化，并实现 `func run() -> Variant`。
`run()` 的返回值**原样**放进结果的 `result`——工具不解释它，脚本自己定义成败。

返回：

| 字段 | 含义 |
|---|---|
| `path` | 实际运行的 `res://` 路径（规范化之后） |
| `ok` | 脚本**跑完了**才为 true。脚本自己"业务上失败"要写在 `result` 里，不影响它 |
| `result` | `run()` 的返回值，原样 |
| `logs` | 运行期间该脚本产生的 `print()` / `push_error` / `push_warning` 输出行 |
| `truncated` | `logs` 是否被截断（上限 200 行、单行 500 字符） |
| `ms` | 加载 + 实例化 + `run()` 的耗时（毫秒） |

失败分两层：

| 情况 | 错误码 | data |
|---|---|---|
| 文件不存在 / 不是 `.gd` / 不是 `res://` / 含 `..` 穿越 | `-32007 not_found` | `path`、`reason` |
| 读到了但跑不起来（解析错误、抽象类、`new()` 失败、缺 `run()`、`run()` 调用失败） | `-32011 precondition_failed` | `path`、`phase`（`load` / `instantiate` / `call`）、`detail`（原始错误文本）、`logs`、`truncated`、`ms` |
| `timeout_ms` 越界或类型不对 | `-32602 invalid_params` | `param`、`min`、`max`、`got` |

## 超时不会打断已开始的脚本（这一条别读漏）

`timeout_ms` **只在开始前**校验预算（默认 5000，范围 1..60000），**不是中断期限**。

理由不是"还没做"，而是做不到：工具在主线程上跑，脚本一旦进入 `run()`，主线程就在
GDScript 的字节码循环里，没有协作式中断点，引擎也没有"从外部杀掉一个正在执行的函数"
的手段。所以我们不启动定时器、不伪造 `Cancelled`、也不往 `logs` 里塞自己造的行；
真实耗时如实放在 `ms` 里，调用方据此判断这次是不是跑太久。

要"能被真正打断"的执行，需要另一个设计（子进程 / 独立线程 + 协作让出），
那是新工具的事，不是把这个工具的注释写得更乐观一点就能解决的。

## 为什么捕获日志走 Logger，而不是劫持 stdout

`print()` → `OS::print` → `Logger::logv`，`push_error()` → `OS::printerr` → 同一个
`logv`（见 `core/os/os.cpp` 与 `core/string/print_string.cpp`）。所以只要在运行期间
挂一个 `Logger` 子类当 sink，就能拿到脚本的全部输出，既不用改 GDScript，也不用碰
stdout——后者在 Windows 上还要跟宿主进程抢同一个句柄。

写法照 `event/engine_logger.cpp`，包括那条硬约束：**不要 `memdelete` 别人的对象**。
`Logger` 的所有权在 OS 的 `CompositeLogger` 手里（`core/io/logger.cpp` 在引擎拆除时
逐个 delete），而 4.8 的 `OS` 只有 `add_logger` 没有 `remove_logger`。所以本目录的
sink 只 `memnew` 一次、注册一次，运行期间用 `active` 标志开关，**永不注销、永不删除**。

采集只认发起调用的那个线程：脚本若自己起了线程并 `print`，那些行不会混进本次 `logs`。

## 为什么单独一个目录

`tools/builtin` 的直接子项已到 `specs/layout.toml` 宽度上限，按 `input/`、`resource/`、
`runtime/`、`scene/` 的惯例下沉一层。这里只有一个 TU，`SCsub` 用
`tools/builtin/script/*.cpp` 通配收集。

## 边界

1. **不复用 `resource/` 的路径沙箱 helper**：那个是为"读写用户文件"写的（允许 `user://`、
   返回绝对路径），这里只需要「`res://` 下的 `.gd`」。少一个跨目录依赖，也少一处规则漂移。
2. **能力位分两档**：`create` / `patch` 是 `fs.write`（写档），`test_run` 是
   `engine.script`（`specs/capabilities.toml` 的 `[group.danger]`）——只有它执行任意代码。
3. **`undo = false`**：脚本文件不进撤销栈；`test_run` 跑起来的副作用更不可能回滚。
   需要可撤销的改动，请用 `scene.*` / `resource.*` 的写工具。
4. **`test_run` 不支持 `dry_run`**：执行代码没有"预演"这回事。`create` / `patch` 支持，
   且 `dry_run` 一个字节都不落盘。