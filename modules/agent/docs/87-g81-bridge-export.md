# G81：外部桥快路径、批量协议与带 agent 的导出游戏

> 状态：已完成。**G82 后续修正了本文 §1、§2.3、§5.3 的两个结论：
> `workspace.read` 已做到 p50 亚毫秒，`agent/snapshot` 已提供 opt-in 去重；
> 以 [88-g82-fast-read.md](88-g82-fast-read.md) 为准。**
> 工具面仍是 **105 个 / 12 个能力位**（`tools/batch` 是 JSON-RPC
> 方法，不新增产品工具；`agent/snapshot` 不改响应形状）。
> 构建：editor `%TEMP%\g81-build-3.log` EXIT=0（约 1:04）；
> `template_debug` `%TEMP%\g81-template-3.log` EXIT=0（约 11.10 s）。
> 真机：G7 PASS、G80 network 21/0、G80 export 11/0、G81 export-agent
> **14/0**、G76 167/0、G1 83/0、G2 103/0、G3 187/0、G64 43/0、G65 75/0、C6 3/3。
> 官方外部基准 `G7_BENCH=PASS`（`%TEMP%\g81-b1-1.log`）。

## 1. 这轮补了什么

G80 留下的四件事里，这轮落地了三件，并把第四件的边界测清楚了：

| G80 留下的口子 | G81 的结果 | 实测 |
|---|---|---|
| `agent/snapshot` 仍被主线程帧调度锁在 ~7 ms | `agent/snapshot` 增加 IO 线程结果缓存；主线程只重建一次完整 result | p50 **6.97 ms → 2.02 ms**（约 3.4×） |
| 批量/流水线只有客户端侧并发，没有协议级批处理 | 新增 JSON-RPC `tools/batch`，一次请求最多 32 条工具调用 | 20 条/批，每调用 p50 **0.72 ms**，约 **1.38k calls/s** |
| 导出的 Windows 游戏不含 agent | `template_debug` 拆净 editor-only 符号；`external_port>0` 时游戏进程也起桥 | 带 agent 模板 79,770,112 bytes；导出游戏 **14/0** |
| `agent/snapshot` 的 `capabilities` / `tools` 重复 69 KB | G81 未做；**G82 已提供 opt-in `dedupe=true`** | 响应 139,467 → 70,041 bytes |

`workspace.read` 在 G81 时仍是 **7.02 ms**，当时判断“不可能稳定低于 1 ms”；
G82 把纯文件读移到 IO 线程后，p50 已到 **851.1 µs**。本文 §5.3 的旧下限分析
只解释了 G81 的帧调度，不适用于 G82 的 IO 线程直读路径。

## 2. `agent/snapshot` 的 IO 线程缓存

### 2.1 实现

`engine/modules/agent/external/external_server.h` 新增：

- `snapshot_result_json`：主线程构造好的完整 result JSON（不含 `id`）；
- `snapshot_result_ready`；
- `snapshot_result_generation`：与 `AgentHost` 的工具缓存 generation 对齐；
- `snapshot_result_mutex`。

主线程处理 `agent/snapshot` 时，在原有 `get_snapshot` 之后把完整 result 序列化一次，
发布到上述字段。IO 线程的 `_try_fast_agent_snapshot()` 满足以下全部条件时，
直接用缓存的 result 拼 `{"jsonrpc":"2.0","id":...,"result":<cached>}`：

1. 连接已授权；
2. `requests` 队列为空；
3. `main_inflight == 0`（没有主线程正在处理的请求）；
4. 待发响应数未超过上限（32）；
5. 缓存 `ready` 且 generation 与当前 `AgentHost` 工具缓存一致。

复制 body 后再校验一次 `ready` 和 generation，避免复制期间被主线程替换或失效。

### 2.2 失效规则

任何**非** `agent/snapshot` 的主线程请求进入 `_handle()` 时，都会调用
`_invalidate_snapshot_result()`。因此：

- `tools/call`、`workspace.read`、tier 变化、`initialize`、事件变更之后，
  下一次 snapshot 必然回落主线程重建；
- snapshot 自己不会让自己失效，连续 snapshot 才能命中缓存；
- 快路径不返回 `call_count` 之外的旧状态，因为缓存只在“没有其他主线程请求”
  的窗口内被使用。

`tests/g7_external.py` 的断言覆盖了这条语义：

1. 连续两次 `agent/snapshot`，第二次命中缓存后 result 与第一次完全一致；
2. 再做一次 `workspace.read`；
3. 第三次 snapshot 的 `call_count` 必须大于第一次。

### 2.3 为什么 G81 没去重（G82 已补 opt-in）

`agent/snapshot` 当前响应约 **139,467 bytes**，其中 `capabilities` 与 `tools`
各 69 KB，内容完全重复。G81 的顾虑是：

- `b1` 记录的 serialize 只有 **98.8 µs/次**；
- 省 69 KB 对 2 ms 的 p50 没有可测收益；
- 会改对外响应形状，任何按 `result.capabilities` / `result.tools` 读的客户端
  都要改。

所以 G81 保留兼容形状。G82 没有改默认形状，而是加了
`params.dedupe=true` 的 opt-in 形状（省略 `capabilities`、只留 `tools`、
加 `deduped=true`），默认客户端不受影响。实测 dedupe p50 **1,277.2 µs**，
响应 **70,041 bytes**，见 [88-g82-fast-read.md](88-g82-fast-read.md)。

## 3. `tools/batch`

### 3.1 协议

请求：

```json
{
  "jsonrpc": "2.0",
  "id": 7,
  "method": "tools/batch",
  "params": {
    "calls": [
      {"id": "a", "name": "workspace.read", "arguments": {"path": "project.godot"}},
      {"id": "b", "name": "audio.query", "arguments": {}}
    ]
  }
}
```

响应：

```json
{
  "jsonrpc": "2.0",
  "id": 7,
  "result": {
    "count": 2,
    "results": [
      {"index": 0, "id": "a", "result": {"content": [], "isError": false}},
      {"index": 1, "id": "b", "result": {"content": [], "isError": false}}
    ]
  }
}
```

边界：

- `calls` 必须是数组，最多 **32** 条；超过直接 JSON-RPC `-32602`；
- 每条是 `{id?, name, arguments?, confirm?, dry_run?, session_id?}`；
- 单条未知工具 / 参数错误只在对应 `result.isError` 中返回，**不终止整批**；
- 每条调用复用 `_call_tool_mcp()`，包括动态确认 token 的处理；
  `tools/call` 也改成走同一个 helper，避免两条路径的确认语义分叉；
- 批内按数组顺序串行执行，不并行写同一场景；这是有意的：工具层的
  `UndoRedo` 和场景版本不是线程安全的。

### 3.2 测试

`tests/g7_external.py` 新增：

- 3 条 batch（两条真实 `workspace.read`、一条不存在工具）：`count=3`，
  前两条成功、第三条 `isError=true`；
- 33 条 batch 返回 `-32602`；
- 连续 snapshot 缓存 + `workspace.read` 后 snapshot 失效。

`tests/g81_export_agent.py` 在**导出的游戏进程**里再调一次 batch
（两条 `audio.query`），证明批量协议不只存在于编辑器。

## 4. 导出的游戏真正带 agent

### 4.1 模板链接的 32 个未解析符号

`template_debug` 打开 `module_agent_enabled=yes` 后，链接器报 32 个未解析符号，
集中在三个文件：

| 文件 | 缺失符号 | 处理 |
|---|---|---|
| `audio/audio_playback.cpp` | `EditorInterface::get_singleton`、`get_edited_scene_root` | editor include 与 `parse_audio_player` / `audio_collect_players` 整体进 `#ifdef TOOLS_ENABLED`；模板分支 `tool_audio_playback` 返回 `unsupported` |
| `world/world_tools.cpp` | `EditorInterface::get_edited_scene_root/save_scene`、`EditorUndoRedoManager::*` | editor include 加 guard；`edited_root()` 模板返回 `nullptr`；`navigation.bake` / `physics.mutate` / `world.mutate` / `particles.mutate` 整函数进 guard，模板分支返回 `unsupported` |
| `project/project_tools.cpp` | `EditorExport` / `EditorExportPreset` / `EditorExportPlatform` | `editor/export/*` 加 guard；export helper、`tool_project_info` 的 preset 收集、`tool_export_preset` / `tool_export_run` 全部进 guard，模板分支返回 `unsupported` |

模板构建还暴露 `project_tools.cpp` 的 `TypedArray<StringName>` 未定义，已补
`#include "core/variant/typed_array.h"`。

结果：`template_debug` 构建 EXIT=0，产物
`D:\godot-master\godot-master\bin\godot.windows.template_debug.x86_64.exe`
**79,770,112 bytes**（2026-12-03 09:07:07）。它已不是 G80 的 no-agent 模板
（77,617,152 bytes）。

### 4.2 游戏进程起桥

`agent_host.cpp` 的外部桥启动条件从：

```cpp
external_port > 0 && editor_mode
```

改为：

```cpp
external_port > 0
```

注释明确：同一本机桥服务编辑器和导出游戏；工具可见性仍由 host tier 和
`editor_mode` 决定，游戏进程只暴露运行时工具。游戏进程不会因为起桥而获得
`scene.save` / `export.run` 等 editor-only 工具。

### 4.3 导出测试与两个坑

`tests/g81_export_agent.py` + `tests/fixtures/g81-export-agent/`：

1. 在 `Path.home()` 下建临时目录（不用 `%TEMP%` 的 ACL）；
2. `export.preset` 建 Windows preset，选项：
   - `custom_template/debug` 指向上面的模板；
   - `debug/export_console_wrapper=1`；
   - `debug/export_debug_symbols=0`；
   - `binary_format/embed_pck=False`；
   - `binary_format/architecture=x86_64`；
3. `export.run` 导出 `build/game.exe` / `game.pck` / `game.console.exe`；
4. 启动 `game.console.exe --headless --agent-allow-danger
   --agent-external-port=... --agent-external-token=...`；
5. TCP NDJSON：`initialize` → `tools/list` → `tools/batch` → `engine.quit`；
6. 检查日志含 `G81_GAME_READY` 与 `AGENT_EXTERNAL_LISTENING`。

两个坑：

- **Windows preset 默认 `debug/export_debug_symbols=1`**。自定义模板没有
  `.debugsymbols` / `.debugsymbols.zip` 时，平台直接报 `error=5`：
  `Export Debug Symbols is set, but no export template ... found`。
  测试必须显式写 `debug/export_debug_symbols=0`；这不是 preset 没生效。
- **`%TEMP%` 的 ACL 仍然读不到同目录 pck**。导出验证只在
  `Path.home()` / `Documents` 等正常 ACL 目录做，G80 的结论继续有效。

结果：**14 passed / 0 failed**（`%TEMP%\g81-export-agent-6.log`）：

- preset 创建、可见、dry-run `can_export=true`；
- 导出产物存在（console wrapper、pck）；
- 游戏桥 `initialize` 成功；
- 游戏暴露 `runtime.run` / `engine.quit`，不含 `scene.save` / `scene.open` /
  `scene.mutate` / `export.run`；
- 游戏接受 `tools/batch`（两条 `audio.query`）；
- `engine.quit` 返回码 0，日志含主场景与桥监听标记。

游戏模式可见工具仍约 **53** 个，包含只读的 `workspace.read`、`workspace.apply_patch`、
`audio.query`、`git.checkpoint`。这说明“游戏只暴露运行时工具”应按
`editor_only` 标记理解，而不是按“所有文件/工程类工具都不可见”理解；
`workspace.read` 没有标 `editor_only`，是既有产品边界，不是本轮导出桥的回归。

## 5. 性能数据

### 5.1 单条

同一台机、同一 editor、`benchmarks/b1_external.py --calls 200`：

| 方法 | G80 p50 µs | G81 p50 µs | 变化 |
|---|---:|---:|---:|
| `tools/list` | 1439.5 | **1839.8** | 1.28×（运行间波动，多次 1.44–1.89 ms） |
| `agent/snapshot` | 6967.4 | **2023.8** | **3.44×** |
| `workspace.read` | 6982.3 | **7018.2** | 1.00× |

G81 的 p95：snapshot 3,324.3 µs，tools 2,231.6 µs，workspace 8,941.5 µs。
数据在 `benchmarks/g81-final.json`，日志 `%TEMP%\g81-b1-1.log`；
`G7_BENCH=PASS`（门限 p95 ≤ 100,000 µs）。

### 5.2 批量

`benchmarks/g81_batch.py --count 20 --batches 20`：一次 `tools/batch` 发 20 条
`workspace.read`，再读一条回包，重复 20 批：

| 指标 | p50 | p95 | max |
|---|---:|---:|---:|
| 每批总耗时 | 14,491.8 µs | 21,126.6 µs | 29,142.9 µs |
| 每调用摊销 | **724.6 µs** | 1,056.3 µs | 1,457.1 µs |

按每调用 p50 折算 **1,380.1 calls/s**；批内 20 条都是真实 `workspace.read`
（`isError=false`），不是空调用。数据 `benchmarks/g81-batch.json`。

与 G80 的流水线对比：G80 一次发 20 条 `tools/list` 再读 20 条回包是
6,621.2 µs/批（331.1 µs/请求，3,021 req/s）；G81 的 batch 把 20 条**有状态读**
压到 14,491.8 µs/批（724.6 µs/调用）。两者不是同一语义：流水线是 20 个独立 RTT，
batch 是 1 个 RTT + 20 次主线程 dispatch；batch 更适合 agent 一次返回多个
并行工具调用。

### 5.3 G81 为什么没有亚毫秒（G82 已推翻）

G81 时 `tools/list` 的 IO 快路径已经是“IO 线程直接回包”，它的 p50 仍有 1.84 ms。
当时的分析是：

- IO 线程每轮 `response_cv.wait_for(500 µs)`；Windows 定时器粒度会把
  500 µs 拉到约 1 ms；
- localhost TCP 往返 + Python `readline`；
- 客户端本身的调度；
- `workspace.read` 仍要进主线程，7.02 ms 是帧下限。

这个分析只对**当时的实现**成立。G82 增加 reader helper（1 ms 可读唤醒），
并把纯文件读移出主线程后：

- `tools/list` p50 降到 0.80–1.07 ms；
- `workspace.read` p50 降到 851.1 µs（多次 788–1,045 µs）；
- `agent/snapshot` dedupe 1,277.2 µs。

所以“单条不可能稳定低于 1 ms”的判断是错的：**中位数可以亚毫秒**。但 p95 仍在
2.2 ms 左右，单次不能保证 <1 ms；这一点在 G82 文档里明确保留。见
[88-g82-fast-read.md](88-g82-fast-read.md)。

## 6. 构建与回归

构建前必须删 `D:\godot-master\godot-master\modules\modules_enabled.gen.h`，
否则增量构建会沿用上一次 template/editor 配置。editor 构建先杀
`godot.windows.editor*`。

```powershell
# editor（必须显式关掉构建树里的旧 agenthost 模块）
cd D:\godot-master\godot-master
$env:PYTHONPATH="$env:TEMP\scons_pkg"
& D:\Dev\Python315\python.exe -c "import sys; from SCons.Script import main; sys.exit(main())" `
  platform=windows target=editor module_agenthost_enabled=no module_agent_enabled=yes accesskit=no d3d12=no -j6

# template_debug（带 agent，同样要关 agenthost）
& D:\Dev\Python315\python.exe -c "import sys; from SCons.Script import main; sys.exit(main())" `
  platform=windows target=template_debug module_agenthost_enabled=no module_agent_enabled=yes accesskit=no d3d12=no -j6
```

本轮结果：

| 测试 | 结果 | 日志 |
|---|---:|---|
| G1 smoke | 83/0 | `%TEMP%\g81-reg-g1_smoke.log` |
| G2 smoke | 103/0 | `%TEMP%\g81-reg-g2_smoke.log` |
| G3 smoke | 187/0 | `%TEMP%\g81-reg-g3_smoke.log` |
| C6 游戏模式 | 3/3（read 23 / write 42 / danger 53） | `%TEMP%\g81-reg-c6_game.log` |
| G64 | 43/0 | `%TEMP%\g81-reg-g64_fourteen_capabilities.log` |
| G65 | 75/0 | `%TEMP%\g81-reg-g65_unified_object.log` |
| G76 | 167/0 | `%TEMP%\g81-reg-g76_tools.log` |
| G7 external | PASS | `%TEMP%\g81-reg-g7_external.log` |
| G80 network | 21/0 | `%TEMP%\g81-reg-g80_network.log` |
| G80 export | 11/0 | `%TEMP%\g81-reg-g80_export.log` |
| G81 export-agent | **14/0** | `%TEMP%\g81-export-agent-6.log` |

契约：`tools/check.py` → **105 tools / 12 capabilities / 93 Python files**；
`tools/gen-tool-specs.py --check` 通过。

## 7. 已知边界

- `agent/snapshot` 的缓存只对“连续 snapshot 且中间没有其他主线程请求”有效；
  任何工具调用、tier 变化、initialize 都会让它回落主线程。这不是“实时快照”，
  而是“同一状态下的重复读取加速”。
- `tools/batch` 串行执行，不并行；32 条是硬上限。写工具仍逐条走确认门，
  批内某条需要确认时按现有 `confirmation_required` 语义返回，不伪造批准。
- 游戏进程的桥默认只监听显式传入的 `--agent-external-port`；不传就不起桥。
  游戏模式可见工具按 `editor_only` 过滤，约 53 个；`workspace.read` 仍在其中。
- 导出 Windows preset 必须显式关 `debug/export_debug_symbols`，否则自定义模板
  会因缺 `.debugsymbols` 报 `error=5`。
- `%TEMP%` 的 ACL 问题继续存在；导出验证不要用 `%TEMP%`。
- 模板二进制不能拿 `--path` 跑 loose project（`disable_path_overrides`），
  必须通过导出的 `game.console.exe` + pck 验证。
- 本轮未做：G1/G2/G3 之外的旧里程碑全量重跑。snapshot 去重与单条
  `workspace.read` 亚毫秒已由 G82 补上，见
  [88-g82-fast-read.md](88-g82-fast-read.md)。
