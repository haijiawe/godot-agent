<!--
dir
purpose: 命令行调试工具：hello/list/call/stats/batch/repl
owner: control-plane
layer: 4
depends: [protocol, client]
forbidden: [mcp]
-->
# control-plane/crates/agentctl/ — 人用的命令行入口

## 为什么需要它（不是"顺便做个 CLI"）

在它之前，想调一次工具必须手写 Python 脚本去建 WebSocket、发 `agent.hello`、
拼 JSON-RPC 信封、拆 `{ok, result, undo_seq, ms}`。这有三层代价：

1. **验证变慢**：每验证一个工具都写一个一次性脚本，脚本本身出错时很难分清是
   "引擎错了"还是"我的脚本错了"。M1 阶段我被这个坑过两次（探针发
   `scene.tree.get` 而不是 `tools.call {name:"scene.tree.get"}`，得到 `-32601`，
   一度以为是分发器坏了）。
2. **人无法旁观**：用户想看 agent 到底能做什么，只能读文档。CLI 一行
   `agentctl list` 就把"这台机器上现在能用的工具"列出来。
3. **故障现场丢失**：出问题时最需要的是"原样的请求和原样的回包"。CLI 带
   `--json` 能直接粘给我。

## 它怎么连

用 `agenthost-client` crate（`control-plane/crates/client`）——那个 crate 已经有
握手、重连、超时、`RpcError` 分类。**agentctl 自己不做传输**，只做：

- 子命令解析
- 把 `tools.list` 的结果排成人能读的表
- 把错误码渲染成"是什么 + 该怎么办"（code / name / message / hint / retry）
- `--json` 原样输出，便于贴日志

## 谁不该用它

MCP 客户端（Claude Desktop、Cline 等）走的是 `crates/mcp`，那条链路是
stdio + `tools/list`/`tools/call`。agentctl 是**人**用的，不进 MCP 链路，
所以 `forbidden: [mcp]`——不是不能反依赖，而是不该把两者的输出格式混在一起。

## 用法

见 `src/README.md` 与本 crate 的 `--help`。示例：

```
agentctl hello  --port 4141 --caps scene.read,engine.read
agentctl list   --detail params
agentctl call   scene.tree.get --args '{"depth":2}' --json
agentctl call   scene.node.create --args '{"name":"AgentProbe","type":"Node3D"}' --dry-run
agentctl stats
```