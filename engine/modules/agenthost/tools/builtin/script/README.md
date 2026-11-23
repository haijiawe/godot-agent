<!--
dir
purpose: 脚本测试执行：在引擎进程内跑项目里的 GDScript 测试脚本
owner: engine
layer: 3
depends: [protocol, handle, dispatch]
forbidden: [io]
-->
# engine/modules/agenthost/tools/builtin/script/ — 脚本测试执行

一个工具，解决一件事：让 agent 把"我改完了"变成"我跑过了，这是结果"。
`script.test_run` 在**当前引擎进程**里加载项目里的一个 `.gd`，`new()` 出来、
调它的 `run()`，把返回值与运行期间的输出行一起收回去。

| 文件 | 内容 |
|---|---|
| `script_tools.h` | 注册入口声明 `register_script_tools(ToolRegistry &)`；只前向声明 `ToolRegistry`，不 include dispatch 头 |
| `script_tools.cpp` | `script.test_run` 的实现：路径校验、加载/实例化/调用三段相位、日志 sink、`kScriptTools[]` 表与注册函数 |
| `README.md` | 本文件 |

## 契约（写进工具 description，也是测试断言的依据）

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
2. **能力位是 `engine.script`**（`specs/capabilities.toml` 的 `[group.danger]`）：
   它执行任意代码，所以只在申请了危险位的会话里可见。
3. **`undo = false`**：脚本可能改了场景、写了文件、起了线程。与其假装能回滚，
   不如干脆不承诺——需要可撤销的改动，请用 `scene.*` / `resource.*` 的写工具。
4. **不支持的 `dry_run`**：`dry_run = false`。执行代码没有"预演"这回事。