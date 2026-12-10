# 264 — MCP stdio 桥

> 引擎外部桥已经是 `initialize` / `tools/list` / `tools/call` 的 JSON-RPC 形状，但它是本机 TCP NDJSON，不是 MCP transport。
> 本轮补一个**独立 Python stdio 侧车**，把 MCP 客户端接到同一个 dispatcher：能力位、确认门、UndoRedo、审计都不复制。

## 1. 结构

```text
MCP client
  │  stdio, newline-delimited JSON-RPC
  ▼
tools/mcp_server.py
  │  local TCP, newline-delimited JSON-RPC
  ▼
Godot editor --agent-external-port/token
  └─ AgentHost dispatcher（原路径）
```

侧车只做三件事：握手、转发 `tools/list`、转发 `tools/call`。它不实现工具，不读项目文件，不持有工具 schema 的第二份副本。

## 2. 启动

编辑器：

```powershell
godot --editor --path <project> `
  --agent-external-port=7788 `
  --agent-external-token=change-me
```

侧车：

```powershell
python tools/mcp_server.py --port 7788 --token change-me
```

也支持环境变量，避免 token 出现在进程列表：

```powershell
$env:AGENT_PORT="7788"
$env:AGENT_TOKEN="change-me"
python tools/mcp_server.py
```

MCP 客户端配置示例：

```json
{
  "mcpServers": {
    "godot-agent": {
      "command": "python",
      "args": ["E:/path/to/godot-agent-v2-wt/tools/mcp_server.py"],
      "env": {"AGENT_PORT": "7788", "AGENT_TOKEN": "change-me"}
    }
  }
}
```

## 3. 方法

| MCP 方法 | 行为 |
| --- | --- |
| `initialize` | 返回客户端请求的 `protocolVersion`（缺省 `2024-11-05`）、`tools.listChanged=false`、`serverInfo={name:"godot-agent-mcp",version:"0.1.0"}` |
| `notifications/initialized` | 不回复 |
| `ping` | 返回 `{}` |
| `tools/list` | 原样转发编辑器的 `{tools:[{name,description,inputSchema}]}` |
| `tools/call` | 转发 `name/arguments`；编辑器返回的 `content`、`structuredContent`、`isError` 原样回给客户端 |

`tools/call` 的 `params.dry_run` / `params.confirm` 会透传；标准 MCP 客户端也可以放在 `params._meta` 里，侧车同时读取这两个位置。T3 工具不会被自动签字，确认门仍由编辑器判定。

编辑器返回 JSON-RPC error 时，侧车转成 `result.isError=true` 的 tool 结果，避免 MCP 客户端把一次工具失败当成 transport 崩溃。

## 4. 边界

- **只支持 stdio**：没有 SSE/HTTP transport，没有 `resources/*`、`prompts/*`、进度通知或流式工具结果。
- **单编辑器、单连接**：侧车启动时连一次；编辑器退出或端口变化需要重启侧车。断线不会自动重连。
- **本机明文**：和外部桥一样，token 走本地 TCP，不提供 TLS；不要绑到公网。
- **工具面是默认会话**：`tools/list` 反映编辑器默认会话的可见工具；危险档工具仍要编辑器以 `--agent-allow-danger` 启动。
- **确认**：写工具返回 `confirmation_required` 时，客户端需要自己完成确认再带 `confirm=true` 重试；侧车不替用户点头。
- **不替代原生工具层**：MCP 只是外部入口；引擎内 LLM、Workbench 和团队子代理仍走原生 dispatcher。

## 5. 验收

| 测试 | 结果 | 说明 |
| --- | --- | --- |
| `tests/g268_mcp_server.py` | **12 / 0** | 真编辑器 + 真 stdio 子进程：initialize、tools/list ≥100 且含 `workspace.read/scene.query`、workspace.read 成功、未知工具 `isError=true`、`_meta.dry_run` 到写工具不落盘、ping、干净退出 |
| `tools/check.py` | OK | 122 tools / 23 岗位；191 个 Python 文件语法通过 |

证据：[g268.txt](evidence/g268/g268.txt)、[check.txt](evidence/g268/check.txt)
