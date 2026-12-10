# G82：单条 `workspace.read` 亚毫秒与 `agent/snapshot` 去重

> 状态：已完成。工具面仍是 **105 个 / 12 个能力位**，没有新增产品工具。
> 构建：editor `%TEMP%\g82-build-6.log` EXIT=0（51.45 s）；`template_debug`
> `%TEMP%\g82-template-1.log` EXIT=0（25.29 s），产物 **79,782,912 bytes**。
> 真机：G82 fast-read **22/0**、G7 PASS、G1 83/0、G2 103/0、G3 187/0、
> C6 3/3、G64 43/0、G65 75/0、G76 167/0、G80 network 21/0、G80 export 11/0、
> G81 export-agent **14/0**。官方外部基准 `G7_BENCH=PASS`。

## 1. 这轮补了什么

G81 文档把两件事判成“不可能”或“需要协议升级”，G82 都把前提拆开重做了：

| G81 的判断 | G82 的做法 | 实测 |
|---|---|---|
| 单条 `workspace.read` 不可能稳定低于 1 ms，因为主线程帧调度 + 500 µs 轮询 | IO 线程 1 ms 可读唤醒 + 纯文件读在 IO 线程完成，主线程只回放 bookkeeping | p50 **7,018.2 → 851.1 µs**（多次 788–1,045 µs） |
| `agent/snapshot` 去重会改契约，收益只有约 99 µs | 提供 opt-in `params.dedupe=true`，默认响应形状不变 | dedupe p50 **1,277.2 µs**；响应 **139,467 → 70,041 bytes** |
| `tools/list` 已接近传输下限 | 保留 G81 的 IO 快路径，只补 reader 唤醒 | p50 803–1,065 µs（G81 1,839.8 µs） |

`workspace.read` 的 p50 已经进亚毫秒，但 **p95 仍是 2,248.0 µs**。这不是“每次调用
都 <1 ms”，而是“中位数稳定亚毫秒、尾部仍受 Windows 调度和 Python 客户端影响”。
G81 说“不可能”错在只优化了 IO 等待，没有把真正的文件读移出主线程；G82 的
证据是 `external/stats` 的 `dispatch_us_total` 从约 504 µs/次降到约 289 µs/次，
不是只换了一个更快的轮询。

## 2. `workspace.read` 的 IO 线程快路径

### 2.1 先修唤醒

G81 的 IO 线程每轮 `response_cv.wait_for(500 µs)`，Windows 定时器粒度会把 500 µs
拉到约 1 ms。G82 增加一个 reader helper 线程：

- 只调用 `p_peer->wait(NetSocket::POLL_TYPE_IN, 10)` 检测 socket 可读；
- 不消费字节，IO 线程仍在顶部 `poll()` / `get_partial_data()`；
- 可读时递增 `read_wake_seq` 并 `response_cv.notify_one()`；
- 主线程推响应时也 notify。

这一步把 `tools/list` 从约 1.84 ms 降到 0.80–1.07 ms，但 `workspace.read` 仍在
约 6.95 ms：它必须进主线程队列，等下一帧 `ExternalServer::poll()`。7 ms 是编辑器
帧调度下限，不是 IO 等待。

### 2.2 把纯读核心移出主线程

`workspace/workspace_read.h/.cpp` 拆出：

```cpp
ToolResult workspace_read_resolved(const PathSandbox &p_sandbox, const Dictionary &p_args);
```

原 `tool_workspace_read(ToolContext &)` 只做一次转发。纯读核心保留原有的沙箱解析、
4 MiB 上限、UTF-8/BOM、`offset`/`limit`、`sha256` 与 `mode=tree`。

`ExternalServer::_try_fast_workspace_read()` 在 IO 线程完成：

1. 只接受 `tools/call` 且 `name == "workspace.read"`；
2. 只接受默认 session，`confirm` / `dry_run` 一律回落；
3. 用 `host->validate_tool_args_for_fast_path()` 按注册 schema 校验并补默认值；
4. `mode` 必须是 `file`，`tree` 回落主线程（目录遍历可能触碰上千文件）；
5. 用 `workspace_read_resolved()` 读文件；
6. 用原子 `host->allocate_call_id()` 生成 `call-N`；
7. 立刻构造 MCP 结果并 `_push_response()`；
8. 同时压一条 `internal=true` 的 `external/complete_read` 到主线程队列，回放
   `task_store.record_tool_result()`、`call_count`、`call_times_us`、审计、事件和
   `last_call`。

`ExternalServer::poll()` 对 `internal` 请求不经过 `_handle()`，而是直接
`_invalidate_snapshot_result()` + `host->complete_external_read()`，避免客户端伪造
`external/complete_read`。下一次 `agent/snapshot` 因为队列里有 internal 请求会回落
主线程，先完成 bookkeeping 再重建，所以 `call_count` / `last_call` 不会倒退。
G7 的“`workspace.read` 后 snapshot `call_count` 必须增加”仍然通过。

fast path 不绕过能力位：`workspace_read_fast_ready` 由主线程在发布 tools snapshot
时按 `host->is_tool_visible_default("workspace.read")` 设置；fast path 还要求
`tool_cache_generation == tools_snapshot_generation`。只读会话、写档、危险档的
可见性变化都会让快路径自动失效。

### 2.3 SHA256 直接走 CryptoCore

`workspace_util::sha256_hex()` 原来每次 `HashingContext.instantiate()` + 一次
`PackedByteArray` 拷贝。G82 改为：

```cpp
unsigned char digest[32];
CryptoCore::sha256(src, size, digest);
```

这是单变量改动，实测 `external/stats` 的 `dispatch_us_total` 从 100,874 µs/200 次
降到 57,886 µs/200 次（约 504 → 289 µs/次），p50 从 998.1 → 851.1 µs。哈希结果
不变，G82 的 `sha256` 断言与 G7 的读回断言都通过。

## 3. `agent/snapshot` 去重

> **G83 已把 compact 改为默认**：默认响应只留 `tools` + `deduped=true`；
> `legacy=true` 或 `dedupe=false` 才回下面的 full 形状。本节保留 G82 的 opt-in
> 历史与实测，不要把它当成当前默认契约。当前契约见 [89-g83-g84-agent-polish.md](89-g83-g84-agent-polish.md)。

### 3.1 兼容优先的 opt-in

默认响应保持 G81 形状：`capabilities` + `tools` 两份相同的 69 KB 列表。
只有请求显式带 `params.dedupe=true` 时，响应才变成：

```json
{
  "tools": [ ... 105 个工具 ... ],
  "deduped": true,
  ... 其余 snapshot 字段 ...
}
```

`capabilities` 被省略，因为在这份响应里它与 `tools` 是同一份不可变列表。
`dedupe` 不是 `BOOL` 时回落主线程，按默认形状处理。

实测：

| 形状 | 字节数 | 说明 |
|---|---:|---|
| 默认 full | 139,467 | `capabilities` 与 `tools` 各 69 KB |
| `dedupe=true` | 70,041 | 只留一份 `tools`，加 `deduped` |

连续第二次 `dedupe=true` 命中缓存后，两次 result 完全相等；`tools` 数组与 full
响应里的 `tools` 完全一致。

### 3.2 缓存与失效

`ExternalServer` 同时缓存 full 和 dedupe 两个序列化结果，由
`_publish_snapshot_result(full, dedup)` 一次发布；`_invalidate_snapshot_result()`
同时失效两个。fast snapshot 根据请求里的 `dedupe` 选缓存，复制 body 后再校验
`ready` 和 generation，避免复制期间被主线程替换。

没有改默认 `serverInfo.version`（仍是 2.0.0）。这是“同一协议的兼容形状”，
不是协议版本升级。

## 4. 性能

同一台机、同一 editor、`benchmarks/b1_external.py --calls 200`：

| 方法 | G81 p50 µs | G82 p50 µs | G82 p95 µs |
|---|---:|---:|---:|
| `tools/list` | 1,839.8 | **803.1** | 2,184.8 |
| `agent/snapshot` | 2,023.8 | **2,049.5** | 2,685.7 |
| `agent/snapshot` `dedupe=true` | — | **1,277.2** | 2,159.6 |
| `workspace.read` | 7,018.2 | **851.1** | 2,248.0 |

数据在 `benchmarks/g82-final.json`，日志 `%TEMP%\g82-b1-4.log`。
G82 期间 `workspace.read` 的 p50 多次为 788.0 / 851.1 / 876.2 / 927.5 / 998.1 /
1,045.8 µs，说明中位数已在 1 ms 附近，但单次仍可能被 Windows 调度、Python 客户端
读取或主线程 bookkeeping 的 CPU 竞争推到 1 ms 以上。**不能宣称“稳定每次 <1 ms”**。

`external/stats` 在 200 次读后给出：

| 字段 | 值 | 说明 |
|---|---:|---|
| `dispatch_us_total` | 57,886 | 约 289 µs/次（G82 前 100,874，约 504 µs/次） |
| `dispatch_us_max` | 1,758 | 首次读的沙箱/文件冷路径 |
| `write_us_total` | 3,606 | 约 18 µs/次 |
| `parse_us_total` | 1,976 | 约 10 µs/次 |
| `serialize_us_total` | 556 | 约 3 µs/次 |

`queue_wait_us_*` 的数值仍然异常大，是统计口径/时钟混用，本文不引用。

### 4.1 与 v1 的同机原生对比（G82 当前构建）

`benchmarks/g11_native.py --v1-root ..\godot-agent-main --nodes 100 --rounds 30`
在 G82 构建上重跑，v1 用 `dist` 里的冻结二进制，v2 用当前 `f9d25bf` 构建。
两边都是 100 节点批量 create/undo/redo + 300 次读分发：

| 工作负载 | v1 p50 | v1 p95 | v1 p99 | v2 p50 | v2 p95 | v2 p99 | v2/v1 p50 |
|---|---:|---:|---:|---:|---:|---:|---:|
| 创建 100 节点 | 9,981.0 | 11,431.3 | 12,066.2 | 10,248.8 | 10,782.2 | 11,336.2 | **1.027×** |
| undo 整批 | 7,969.6 | 9,961.0 | 10,037.0 | 6,836.6 | 7,587.7 | 7,689.2 | **0.858×** |
| redo 整批 | 8,026.6 | 9,347.1 | 10,009.1 | 7,438.8 | 8,540.4 | 8,559.8 | **0.927×** |
| 读分发 | 6,560.4 | 8,213.6 | 9,012.2 | 6,978.9 | 7,424.8 | 8,026.9 | **1.064×** |

数据在 `benchmarks/g11_results.json`，日志 `%TEMP%\g82-g11-current.log`。读法：

- create 的 p50 比 v1 慢 **2.7%**，但 p95/p99 更低，属于同量级、尾部更好；
- undo / redo 分别快 **14.2% / 7.3%**，p99 也低于 v1；
- 读分发 p50 比 v1 慢 **6.4%**，p95/p99 更低；
- 这是 100 节点批量负载，不是 4.1 上面的单条 `workspace.read`，两组数字不能混用。

结论：v2 不是“全面最快”，但已经不在外部路径上输给 v1；当前差距主要来自
批量 create 的逐项校验与 `UndoRedo` 成本，不是传输层。单条小读的 0.85 ms 是
G82 新路径的独立结果，v1 没有同工具同协议的对应 A/B。

## 5. 构建配置的坑：必须显式关掉旧 `agenthost`

G82 第一次构建后 benchmark 在 snapshot 阶段报 `ConnectionResetError [WinError 10054]`，
引擎日志尾部是 `RichTextLabel::add_image` / `p_image.is_null()` 与 C++ backtrace。
根因不是 reader 线程并发，而是构建树里还留着 v1 的 `modules/agenthost`：

- 删除 `modules/modules_enabled.gen.h` 重新生成时，SCons 把 `agenthost` 也编进来；
- `AgentHost` 被 `agent` 和 `agenthost` 注册两次，日志出现
  `Class 'AgentHost' already exists` / `Can't register singleton 'AgentHost'`；
- dock 随后在渲染时崩溃。

editor 与 template 都必须显式带：

```powershell
module_agenthost_enabled=no
```

G81 文档的构建命令漏了这一项，已在 `87-g81-bridge-export.md` 回补。

## 6. 测试与边界

`tests/g82_fast_read.py` **22/22**：

- 初始化、`tools/list`、full / dedupe snapshot；
- dedupe 第二次缓存结果完全一致、响应体积小于 full；
- 普通读、分页读、缺失文件 `not_found`、`../` 逃逸 `path_denied`；
- `mode=tree` 回落主线程；
- read 后 `call_count` 增加、`last_call.name == "workspace.read"`。

G7 原有断言继续 PASS，包括 batch、连续 snapshot 缓存、read 后 snapshot 失效。

边界：

- fast path 只服务默认 session + `mode=file` + 无 `confirm`/`dry_run`；
  `tree`、非默认 session、确认门调用都走主线程。
- 响应先到 socket，`call_count` / 审计 / 事件在下一次主线程 poll 才更新；
  紧跟其后的 `agent/snapshot` 会等 internal bookkeeping 完成，不会读到旧计数。
- p50 亚毫秒不等于 p95 亚毫秒；尾部仍受传输和客户端调度影响。
- snapshot 去重是 opt-in，默认响应不变；要用去重必须显式传 `dedupe=true`。

## 7. 构建与回归

```powershell
# editor：必须先杀进程、删 modules_enabled.gen.h
Get-Process godot.windows.editor* -ErrorAction SilentlyContinue | Stop-Process -Force
Remove-Item D:\godot-master\godot-master\modules\modules_enabled.gen.h -Force -ErrorAction SilentlyContinue
cd D:\godot-master\godot-master
$env:PYTHONPATH="$env:TEMP\scons_pkg"
& D:\Dev\Python315\python.exe -c "import sys; from SCons.Script import main; sys.exit(main())" `
  platform=windows target=editor module_agenthost_enabled=no module_agent_enabled=yes accesskit=no d3d12=no -j6

# template_debug（带 agent）：同样要带 module_agenthost_enabled=no
& D:\Dev\Python315\python.exe -c "import sys; from SCons.Script import main; sys.exit(main())" `
  platform=windows target=template_debug module_agenthost_enabled=no module_agent_enabled=yes accesskit=no d3d12=no -j6
```

| 测试 | 结果 | 日志 |
|---|---:|---|
| G82 fast-read | **22/0** | `%TEMP%\g82-fast-read-2.log` |
| G7 external | PASS | `%TEMP%\g82-g7-2.log` |
| G1 smoke | 83/0 | `%TEMP%\g82-reg-g1_smoke.log` |
| G2 smoke | 103/0 | `%TEMP%\g82-reg-g2_smoke.log` |
| G3 smoke | 187/0 | `%TEMP%\g82-reg-g3_smoke.log` |
| C6 游戏模式 | 3/3（read 23 / write 42 / danger 53） | `%TEMP%\g82-reg-c6_game.log` |
| G64 | 43/0 | `%TEMP%\g82-reg-g64_fourteen_capabilities.log` |
| G65 | 75/0 | `%TEMP%\g82-reg-g65_unified_object.log` |
| G76 | 167/0 | `%TEMP%\g82-reg-g76_tools.log` |
| G80 network | 21/0 | `%TEMP%\g82-reg-g80_network.log` |
| G80 export | 11/0 | `%TEMP%\g82-export.log` |
| G81 export-agent | **14/0** | `%TEMP%\g82-export-agent.log` |

契约：`tools/check.py` → **105 tools / 12 capabilities / 94 Python files**；
`tools/gen-tool-specs.py --check` 通过。
