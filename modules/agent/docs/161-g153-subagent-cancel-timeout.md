# G153 子代理 cancel/timeout 覆盖

> G150/G151 记录了两个未直接覆盖的分支：`agent.cancel` 工具入口本身，以及子代理 `status=timeout`。G153 只补测试与夹具，不改生产代码，把这两条从“实现存在”推进到“探针可证”。

## 1. 覆盖点

### 1.1 `agent.cancel` 工具入口

探针不再只调宿主 `llm_subagent_cancel()`，而是通过宿主工具入口：

```gdscript
host.call_tool_ex(
    session_id,
    "agent.cancel",
    {"child_id": tool_cancel_id, "reason": "g153 tool cancel"},
    {"dry_run": false, "chat_id": chat_id}
)
```

断言：

- 调用 `ok=true`；
- 返回 `data.status == "cancelled"`；
- 被取消的子代理确实由当前父 chat 拥有。

该路径覆盖 `tool_agent_cancel()` → `AgentHost::llm_subagent_cancel()` 的工具层入口，而不只是 UI 或宿主内部调用。

### 1.2 `status=timeout`

新增 mock 分支 `G150_CHILD_TIMEOUT`：请求保持 6.5 秒不返回；子代理以 `timeout_ms=5000` 启动。探针等待 `llm_subagent_wait()` 返回：

```text
status = timeout
error  = subagent exceeded 5000 ms
```

G150 探针帧循环足以覆盖 5 秒超时；超时后 `_poll_subagents()` 调 `cancel()` 并把状态置为 `timeout`。

## 2. 验收

G150 新增 4 条断言：

```text
agent_cancel_tool_spawn
agent_cancel_tool_entry
child_timeout_spawn
child_timeout_status
```

结果：

| 项 | 结果 |
|---|---|
| G150 | 17 请求、父工具面 121、子只读工具面 36、**57 PASS / 0 FAIL** |
| G6 | 69 PASS / 0 FAIL |
| G149 / G5 / G7 / G72 | 沿用 G152 回归结果 PASS |
| 构建 | 无引擎代码改动，复用 G152 构建 |
| `tools/check.py` | 121 tools / 12 capabilities / 153 Python files，OK |

证据在 `docs/evidence/g153/`。

## 3. 已知边界

- `agent.cancel` 通过 `call_tool_ex` 直接进入工具层，没有经过外部 NDJSON `tools/call` 或真实模型的 tool-call 组装；后者已有 G7/G150 的工具面覆盖，但本条不再重复。
- 超时测试只断言 `status=timeout` 与错误文案；超时后迟到的 HTTP 响应通常已被 `cancel()` 断开，因此没有把“迟到响应 drain”做成确定性断言。
- 本轮不改生产代码，不新增工具；工具面仍 121 / 12。

## 4. 复现

```powershell
D:\Dev\Python315\python.exe tests\g150_subagents.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe --keep
```
