# G107：统一只读状态面板 `agent/stats`

## 目标

G106 之后，外部 UI 已有 `agent/ui_state`（完整视图）和 `agent/ui_command`（写命令），
但缺少一次调用就能拿到的轻量运行指标。调用方要么拉完整 `ui_state`，要么分别读
`agent/snapshot` 与 `external/stats`，字段口径也不一致。

G107 增加一个只读方法 `agent/stats`：

- 一次返回 Agent、LLM、会话、外部桥四组运行指标；
- 不包含聊天正文、卡片列表、工具全量 schema、审批参数等大字段；
- 与 `agent/ui_state` 共享同一活动会话和 LLM 状态，不引入第二份计数；
- 不改工具面，不新增写路径。

## 契约

方法名：`agent/stats`，无必填参数，`params` 可为对象或省略。

结果：

```json
{
  "ok": true,
  "version": 1,
  "tool_count": 117,
  "agent": {
    "call_count": 12,
    "mode": "edit",
    "tier": "standard",
    "project_root": "E:/project",
    "session_id": "…",
    "sessions": [],
    "task": {},
    "last_call": {},
    "runtime": {}
  },
  "llm": {
    "phase": "done",
    "status": "done",
    "busy": false,
    "step_count": 2,
    "tool_call_count": 1,
    "prompt_tokens": 120,
    "completion_tokens": 30,
    "last_error": "",
    "images_sent": 0,
    "images_dropped": 0,
    "context": {},
    "chat_id": "chat-1",
    "chat_title": "新会话",
    "capabilities": {
      "tools": true,
      "vision": true,
      "context_window": 128000,
      "source": "builtin",
      "matched": "gpt-4o"
    }
  },
  "chats": {
    "count": 1,
    "active_id": "chat-1",
    "active_title": "新会话"
  },
  "external": {
    "requests": 9,
    "notifications": 0,
    "errors": 0,
    "connection_id": 1
  }
}
```

字段来源：

| 字段 | 来源 | 口径 |
| --- | --- | --- |
| `tool_count` | `AgentHost::get_snapshot()["tools"]` | 当前注册工具数，去掉全量 schema |
| `agent` | 同一 snapshot | 去掉 `tools`、`capabilities`、`capability_names`；保留会话、任务、最近调用和 runtime 指标 |
| `llm` | `AgentHost::llm_state()` | 只挑运行指标白名单，不透传 `assistant_text`、卡片、审批记录；G109 起包含模型能力表 `capabilities` |
| `chats` | `AgentHost::llm_chats()` | 会话数与活动会话标识，不返回消息 |
| `external` | `ExternalServer::stats()` | 外部桥累计请求/通知/错误和连接号 |

`agent/stats` 与 `agent/ui_state` 一样受 token 保护；`params` 只作为可选占位，
当前不读取其中的字段。未知参数被忽略，避免调用方把 `agent/stats` 当成命令入口。

## 实现

- `engine/modules/agent/external/external_server.cpp`：`_handle()` 新增
  `agent/stats` 分支。先取 snapshot，抽出 `tool_count`，再删除大字段；
  LLM 只复制白名单键；会话只汇总数量与活动标识；最后附 `stats()`。
- 仅改外部桥，`AgentHost`、`LlmAgent`、`ChatStore` 和工具注册表未改。
- 解释器分发顺序：`agent/snapshot` → `external/stats` → `agent/ui_state` →
  `agent/ui_command` → `agent/stats`；`agent/stats` 和其他非 snapshot 方法
  一样先使 `agent/snapshot` 的缓存失效，再读取当前状态。

## 验证

构建：`module_agent` 增量编译 + editor 链接通过。

`tests/g7_external.py` 在原有 G106 会话/流式/取消断言之后新增：

- `agent/stats` 返回 `ok=true`、`version=1`；
- `tool_count >= 100`（当前实际 117）；
- `agent.call_count >= 1`；
- `external.requests >= 1`；
- `chats.count >= 1`；
- `llm.phase` 为 `idle` 或 `done`；
- 结果中不含 `assistant_text`、`cards`，`llm` 中不含 `approvals`。

真实运行结果：

```text
G7_EXTERNAL=PASS
G7_RESULT=PASS
```

回归：

```text
tools/check.py: 117 tools / 12 capabilities, 128 Python files, checks OK
G6: 48 G6_PASS, G6_FAILURES=0, G6_RESULT=PASS
G73: 22 + 15 项，两进程恢复 PASS
G75: 卡片回归 PASS
```

证据：

- `docs/evidence/g107/build.log`
- `docs/evidence/g107/check.txt`
- `docs/evidence/g107/g7-external.log`
- `docs/evidence/g107/g6-workbench.log`
- `docs/evidence/g107/g6-probe.log`
- `docs/evidence/g107/g73-chat.log`
- `docs/evidence/g107/g75-cards.log`

## 边界

- 这是只读指标面板，不是多客户端配额或远程鉴权；连接仍是单客户端、
  单活动会话。
- `agent` 中的 `last_call`、`runtime` 仍是快照口径，不替代 trace 或账本。
- 审批历史由 G108 持久化到 ChatStore；G107 本身不改变审批写入路径。
- 模型能力表由 G109 提供：`llm.capabilities` 是声明值，`tools=false` 不裁剪工具面，`context_window` 不改上下文预算。
- 多会话并行、精确卡片行定位仍未闭环。
