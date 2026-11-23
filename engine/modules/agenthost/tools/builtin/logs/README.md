<!--
dir
purpose: 日志读取：按来源与级别读取引擎/项目日志的尾部
owner: engine
layer: 3
depends: [protocol, handle, dispatch]
forbidden: [io]
-->
# engine/modules/agenthost/tools/builtin/logs/ — 日志读取

两个只读工具：`logs.list`（有哪几份日志、在哪、多大、存不存在）与
`logs.read`（读某一份的**尾部**，可按级别过滤）。命名空间 `logs`，能力位
`engine.read`，两者都是 `T1`、`undo=false`、`dry_run=false`、`async=false`。

## 文件

| 文件 | 内容 |
|---|---|
| `logs_tools.h` | 对外只两件事：`kLogsTools[]` / `kLogsToolCount`（两张工具表的声明，规格与集成测试直接对照它）与 `register_logs_tools(ToolRegistry&)` |
| `logs_tools.cpp` | 来源表 `kLogSources`、行计数 `_count_lines`、尾部扫描 `_scan_tail`、两个工具函数及其 `ParamSpec` / `ToolDef` 表、注册函数的定义 |
| `README.md` | 本文件 |

## 来源写死，不做成配置

| `source` | 文件 | 说明 |
|---|---|---|
| `editor` | `user://logs/godot.log` | 引擎/编辑器进程自己的日志（Godot 的默认落点） |
| `agent` | `user://logs/agenthost.log` | agenthost 模块自己的日志 |

`user://` 在磁盘上是 `OS::get_singleton()->get_user_data_dir()`。两条来源
写死在 `kLogSources` 里，**不做成参数或配置**：日志文件在哪是引擎自己的事实，
让调用方决定路径，等于给 `engine.read` 开了一个绕过 `fs.read` 路径沙箱的读任意
文件的口子。

回给 agent 的 `path` 一律是 `user://logs/...` 形式。绝对路径（用户名、盘符、
目录布局）是本机事实，不该进协议——与 `../resource/` 同一条铁律。

## 三条行为约定

1. **文件不存在不是错误。** `logs.read` 回 `exists=false` + 空 `lines` +
   `total_lines=0` + `size_bytes=0`，`logs.list` 回 `exists=false`。而且**绝不
   创建文件**：替调用方建一个空的 `agenthost.log`，会让下一次的 `exists` 判断
   开始说假话（"文件在，所以 agent 写过日志"）。
2. **`total_lines` 是文件总行数，不是返回了几行。** agent 靠
   `total_lines` 与 `lines.size()` 的差判断"我是不是只看到了一截"。
3. **`truncated` 表示"上面还有没返回的行"**，成因只有两个：`lines` 上限，
   或尾部扫描的 4 MiB 窗口上限（`kMaxTailScanBytes`）。没撞到文件头时一律
   报 `true`——宁可说真话，也不让 agent 以为拿全了。

## 行数与尾部：为什么不用 `FileAccess::get_as_text()`

日志轮转后会很大，整份载入只为看最后 200 行不划算，而且主线程被按住的正是
出问题最需要人响应的时候。所以：

- **行数**：分块（256 KiB）只数 `'\n'` 字节，不解码——块边界切在多字节字符
  中间也无害。末尾没有换行的文件补一行（`"a\nb"` 与 `"a\nb\n"` 都是 2 行）。
- **尾部**：从末尾开一个 64 KiB 窗口往回找，命中行不够就翻倍，撞到文件头或
  4 MiB 上限为止。起始偏移不为 0 时，第一个元素必然是半行，直接丢掉。

`level` 是**按行文本匹配** `ERROR` / `WARNING`，不是结构化解析：Godot 的日志
本来就没有结构化字段可依（`ERROR: ...` / `WARNING: ...` 就是纯文本）。代价是
行内容里恰好出现这些词也会被算进去——工具的 `description` 里如实写了这一点，
不让 agent 误以为这是分类器。

## 依赖方向

`forbidden` 只有 `io`，与 `../runtime/` 一致：本组只碰 `core/io/file_access.h`
与 `core/os/os.h`，不碰编辑器（`editor/`），也不碰 `io/`（编辑器文件系统层的
分帧 I/O）——读日志不需要分帧，一次读窗口最多 4 MiB。

`depends` 是 `protocol, handle, dispatch`：`ToolOutcome` / `rpc::ErrorCode` 来自
protocol，`ToolContext` 来自 handle，`ToolRegistry` / `ToolDef` / `ParamSpec` 来自
dispatch。没有 `undo`、`event`、`metrics`——只读工具不产生事件，也不写撤销栈。