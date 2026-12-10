# G7：外部入口、打包、CI 与基准

目标：让 v2 不只在编辑器 Dock 里可用。外部进程能通过本地 socket 调用同一套工具；仓库能打成一个可拷走的包；不依赖引擎的那半套检查能进 CI；外部往返有可复现的基准。

## 1. 边界

G7 不引入 Rust 控制面，也不把 MCP SDK 塞进引擎。外部入口是 `engine/modules/agent/external/` 里的一个**本地 NDJSON JSON-RPC 适配器**：

- 只监听 `127.0.0.1`，只在 `--editor` 模式启动；
- 协议形状借 MCP（`initialize` / `tools/list` / `tools/call`），但**引擎内的适配器不声称是 MCP transport**：没有 stdio、没有 SSE、没有 `notifications/*` 流；可选 stdio 侧车见 [264](264-mcp-stdio-bridge.md)，它只做 transport 转发，仍回到同一个 dispatcher；
- 工具执行仍回到 `AgentHost` 的 dispatcher，能力位、确认门、`UndoRedo`、审计与 Dock 内调用完全同一条路径；
- 主线程每帧 `poll()` 一次从请求队列取活；socket 收包、NDJSON 解析与写回在 IO 线程，外部请求不会从 IO 线程重入 dispatcher（G12/G13）。

启动参数：

```text
--agent-external-port=7788
--agent-external-bind=127.0.0.1
--agent-external-token=change-me
```

成功时日志打印 `AGENT_EXTERNAL_LISTENING port=N bind=... tls=... mtls=...`；端口占用或监听失败打印 `AGENT_EXTERNAL_LISTEN_FAILED port=N`，不静默降级。端口为 0 或未给则不启动。`bind` 默认 `127.0.0.1`；G135 起非回环绑定必须同时提供至少 16 字符的 token 和 TLS cert/key，否则 `AGENT_EXTERNAL_AUTH_ERROR` 并拒绝监听。

## 2. 协议

传输是 TCP 上的 NDJSON：一行一个 JSON-RPC 2.0 对象，UTF-8，单条请求上限 4 MiB。

| 方法 | 行为 |
|---|---|
| `initialize` | 校验 `params.token`；成功返回 `serverInfo={name:"godot-agent-v2",version:"2.1.0"}`、`capabilities.tools.listChanged=false`、`sessionId`（有会话时）；G143 起用 `--agent-external-clients-file` 时再返回 `clientId`，一行 instructions |
| `ping` | 返回空对象；`notifications/initialized` 不回复 |
| `tools/list` | 把默认会话可见的工具转成 `{name,description,inputSchema}`；`inputSchema` 是 JSON Schema 子集（object/properties/required，int 带 min/max） |
| `tools/call` | 参数 `name`、`arguments`、可选 `session_id`、`dry_run`、`confirm`；结果同时给 MCP 形状的 `content[].text` 和原始信封 `structuredContent` |
| `agent/snapshot` | 默认返回 compact `get_snapshot()`：mode、tier、project_root、工具数、`tools`、`deduped=true`、call_count、last_call、runtime；`legacy=true` 或 `dedupe=false` 回旧形状（含 `capabilities`） |
| `agent/ui_state` | G106：返回会话列表/活动会话、`llm_state`、卡片、任务、最近调用和 runtime；每次实时序列化，不复用 snapshot 缓存 |
| `agent/ui_command` | G106：`action=new_chat/select_chat/rename_chat/delete_chat/ask/cancel/retry/approve/reject/set_tier/configure`；会话命令沿用 `llm_*` 的 busy/最后会话保护；G132 的 `retry` 可带 `call_id` 重试失败工具；G134 起可再带 `chat_id` 操作后台会话 |
| `agent/stats` | G107：只读聚合 Agent/LLM/会话/外部桥统计；`tool_count` + 精简 `agent` + LLM 白名单 + 会话计数 + `external`，不含正文、卡片、工具 schema 与审批参数 |
| `agent/subscribe` | G43：订阅 `tool/scene/log`（或 `all`），可带 `since_seq`/`log_since_seq`；返回过滤集、最多 256 条事件 backlog 与实时游标 |
| `agent/unsubscribe` | G43：停止 `agent/event` / `agent/log` 推送，清空订阅状态 |

错误分两层：

- 协议错误走 JSON-RPC `error`：坏 JSON/非对象 `-32700`、缺 `method` `-32600`、未知方法 `-32601`、缺 `params.name` `-32602`、token 不符或未先 `initialize` `-32001`。
- 工具错误走 `result.isError=true`，`structuredContent` 里保留 dispatcher 的 `code`（例如 `not_visible`、`conflict`、`confirmation_required`）。

写工具需要确认时，调用方可以带 `confirm=true`：适配器先按正常路径拿到 `confirmation_required`，再向 host 申请一次性 token，带 token 重试一次。没有 `confirm=true` 就原样把确认请求返回给调用方。`dry_run=true` 永远不触发确认。

## 3. 安全模型

- 默认拒绝：`--agent-external-token` 非空时，除 `initialize` 外的方法都要求先完成带 token 的握手；空 token 等于关闭鉴权，只应在隔离环境使用。G135 起非回环绑定强制 token + TLS，mTLS 可选；G143 起可用 clients 文件为每个客户端分配 token，并通过 `reload_external_clients` 在运行中吊销/轮换。
- 只绑回环地址，不监听 `0.0.0.0`，不做 NAT 穿透。
- 没有 TLS；token 走明文本地 TCP，也会出现在进程命令行里。它防的是本机误连与随手调用，不防同机恶意进程。
- 同一时刻只服务一个客户端；第二个连接收到 `-32000 bridge busy: one client at a time`，不会挤掉当前客户端（G13）。
- `tools/list` 反映**默认会话**的可见性；`tools/call` 的 `session_id` 只影响执行，不会临时提权。危险档工具仍要求编辑器以 `--agent-allow-danger` 启动。
- `confirm=true` 的自动签字只适合受信任的本地客户端；不可信客户端应自己走“拿确认请求 → 人工确认 → 带 token 重试”的流程。

## 4. 验收

`tests/g7_external.py` 起真编辑器（`--editor --headless --agent-allow-danger`），从 Python 走真实 TCP，不 mock 协议：

| 组 | 断言 |
|---|---|
| 握手 | 无 token `initialize` → `-32001`；带 token 返回正确的 `serverInfo` 与 `listChanged=false` |
| 发现 | `tools/list` ≥22 个工具，含 `workspace.read/apply_patch`、`scene.mutate`、`runtime.command`；`workspace.read.inputSchema.type=object` 且有 `path` |
| 读 | `workspace.read project.godot` 返回夹具标题 `G7 External` |
| 错误 | 未知工具 `does.not_exist` → `isError=true`，`code` 为 `not_visible` 或 `not_found` |
| 写 | `workspace.apply_patch` 带 `confirm=true` 创建 `g7_created.txt`，磁盘内容 `G7_WRITE_OK` |
| 回读 | 再读 `g7_created.txt` 得到 `G7_WRITE_OK` |
| 坏输入 | `{not json` → `-32700` |
| 快照 | `project_root` 以 `project` 结尾，`call_count >= 3` |
| 重连 | 断开后重新连接，`initialize` 仍成功，`ping` 返回 `{}` |

最近一轮（源码树）：

| 项 | 值 |
|---|---|
| 日志 | `%TEMP%\g7-external-8f3q08re\g7.log` |
| 监听 | `port=58476` |
| 结论 | `G7_EXTERNAL=PASS`、`G7_RESULT=PASS` |
| 已知噪声 | 日志末尾 1 条 `ERROR: Parse JSON failed`，来自坏 JSON 用例，属于预期 |

同一份测试用**发布包内的主程序**再跑一次也通过（`%TEMP%\g7-final-packaged.out`，`G7_RESULT=PASS`）。包被解压到普通用户目录，证明不是“只能在源码树里跑”。

## 5. 基准

`benchmarks/b1_external.py` 通过真实 TCP 打 100 次 `tools/list`、50 次 `agent/snapshot`、25 次 `workspace.read`，结果写入 `benchmarks/latest.json`。当前值：

| 方法 | p50 | p95 | max |
|---|---:|---:|---:|
| `tools/list` | 6947.1 µs | 8066.3 µs | 8940.3 µs |
| `agent/snapshot` | 6816.0 µs | 8302.5 µs | 9301.7 µs |
| `workspace.read` | 6964.4 µs | 7233.8 µs | 7748.7 µs |

门限是 `tools/list` 与 `agent/snapshot` 的 p95 ≤100000 µs，结论 `G7_BENCH=PASS`（`%TEMP%\g7-bench-1.out`）。

这组数不是“纯解析耗时”。适配器每帧只 `poll()` 一次，RTT 包含主线程帧调度等待，所以它衡量的是外部客户端实际感受到的往返上界；比较优化前后应使用同一台机器、同一构建、同一调用次数。

G80 复测（`--calls 200`，`%TEMP%\g80-b1-final4.log`）：`tools/list` p50 1439.5 / p95 2215.9 µs（IO 线程快路径，多次运行 1.44–1.89 ms，约 4–5×），`agent/snapshot` p50 6967.4 / p95 8193.1 µs，`workspace.read` p50 6982.3 / p95 7969.3 µs，`G7_BENCH=PASS`；流水线 20 条 `tools/list` 的 p50 为 6.6 ms/批（约 3.0k req/s），详见 `docs/86`。

## 6. 打包

`tools/package.py` 生成单根 `godot-agent-v2/` 的 zip：

- 源码、文档、`specs/`、引擎模块、`tools/`、`tests/`、`benchmarks/`、`.github/workflows/ci.yml`；
- `manifest.json`（commit、工具数、源文件数、是否含引擎、生成时间）；
- `README-PACKAGE.md`（快速检查、启动外部入口、文档入口）；
- 可选 `--with-exe` 加 Windows 编辑器主程序与 console wrapper。

`--check` 在临时目录构建同一份 zip 并校验：必需文件、git commit、工具数、zip 可读、单根、manifest、包内 README、无绝对路径、无仓库状态/日志、大小；带 `--with-exe` 时再校验引擎二进制。当前 11 项全 PASS。

包内的 `tools/check.py` 可以在解压目录独立跑通；`tests/g7_external.py` 可以用包内主程序跑通。引擎二进制是 Windows x64，其他平台只能打源码包再自建。

## 7. CI

`.github/workflows/ci.yml` 在 Ubuntu + Python 3.11 上跑三件事：

1. `python tools/check.py`（工具契约生成物 + 全部 Python 入口语法）；
2. `python tools/gen-tool-specs.py --check`（`register_tools.cpp` 与 `specs/` 一致）；
3. `python tools/package.py --check`（源码包结构与 manifest）。

CI **不跑真机**：仓库不含 Godot 源码与引擎二进制，托管 runner 上无法在合理时间内构建。真机、外部入口、基准仍在本地按 HANDOFF 的命令跑；把永远红的 job 放进 CI 只会让人忽略它。

## 8. 已知边界

- 不是标准 MCP transport。要接标准 MCP 客户端，需要另写 stdio/SSE 适配器，或把这项工作放到 Rust 控制面。
- 单客户端、无 TLS、无速率限制；4 MiB 以上请求直接拒绝。G13 另有 1024 请求队列上限与 8 MiB 待发上限；慢读客户端会被断开，不会阻塞 IO 线程。
- `tools/list` 不支持按 `session_id` 动态列工具，`listChanged=false`；工具面在会话生命周期内视为静态。
- G43 提供 `agent/event`（工具完成、场景版本变化）与 `agent/log`（进程内日志增量）单向通知；没有进度通知、没有流式工具结果、没有 `notifications/cancelled`；一次 `tools/call` 仍在主线程同步完成，长任务会占帧。
- 事件环 1024 条、订阅响应最多 256 条 backlog、每帧最多 100 event / 200 log；不跨进程聚合，不做事件持久化。详见 [47-g43-external-events.md](47-g43-external-events.md)。
- 基准只覆盖小载荷的发现/快照/读文件，不覆盖大 patch、场景批量写与并发客户端；G13 的慢读/输出上限是应用层验证，不覆盖跨公网 RTT。
- 发布包的 Windows 二进制来自本机构建，未做代码签名；换机器可能触发 SmartScreen。
