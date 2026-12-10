# G153 子代理 cancel/timeout：证据

| 文件 | 内容 | 结果 |
|---|---|---|
| `g150.txt` / `g150-inner.txt` | G150 + G153 cancel/timeout 断言 | 17 请求、父 121 / 子 36、**57 PASS / 0 FAIL** |
| `g6.txt` / `g6-inner.txt` | G6 Workbench 回归 | **69 PASS / 0 FAIL** |
| `check.txt` | `tools/check.py` | 121 tools / 12 capabilities / 153 Python files，OK |

关键 marker：

```text
G150_PASS=agent_cancel_tool_spawn
G150_PASS=agent_cancel_tool_entry
G150_PASS=child_timeout_spawn
G150_PASS=child_timeout_status
G150_FAILURES=0
G150_RESULT=PASS
```

验证点：

- `agent.cancel` 通过 `call_tool_ex` 工具入口取消当前父 chat 的运行中子代理，返回 `data.status=cancelled`。
- 子代理以 `timeout_ms=5000` 启动，mock 延迟 6.5 秒；等待结果 `status=timeout`，错误含 `exceeded`。
- 产物只改测试与夹具，生产代码未变；引擎复用 G152 构建。

复现：

```powershell
D:\Dev\Python315\python.exe tests\g150_subagents.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe --keep
```
