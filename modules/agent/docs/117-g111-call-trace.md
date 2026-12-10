# G111：调用轨迹与精确行定位

## 目标

G105 的卡片只能跳到 Activity 页，不能定位到具体调用；Activity 也只显示最后一条调用，看不出同一轮里的先后顺序。G111 解决三件事：

- 宿主保留最近 64 条工具调用，带参数预览、状态、耗时和调用 ID；
- 卡片上的“活动”按钮按 `call_id` 滚动到对应行，而不是只切页；
- Workbench 能区分模型返回的 `external_call_id` 与宿主权威 `call_id`。

这不是新的工具，也不改变 `tools.call` 的返回结构；工具面仍 **117 tools / 12 capabilities**。

## 契约

### `AgentHost::get_recent_calls(limit=64, chat_id="")`

返回按时间正序排列的数组，最多 `limit` 条。每条记录：

| 字段 | 含义 |
| --- | --- |
| `call_id` | 宿主分配的权威调用 ID |
| `external_call_id` | 模型返回的 `tool_call.id`；直接 `tools.call` 时没有 |
| `chat_id` | 此次调用所属的 Workbench 会话；非 LLM 调用可能为空 |
| `session_id` | Agent 会话 ID |
| `name` | 工具名 |
| `ok` / `code` / `message` | 结果状态 |
| `elapsed_ms` / `elapsed_us` / `dispatch_us` | 工具耗时与分发耗时 |
| `dry_run` | 是否 dry-run |
| `args_preview` | 参数 JSON 的前 600 字符，超出以 `…` 结尾 |
| `at_ms` | 调用开始时的进程 uptime 毫秒 |

`chat_id` 非空时只返回该会话的调用，以及没有 `chat_id` 的宿主直接调用；这样切到新会话不会看到别的会话的工具轨迹。

### 卡片定位

- 工具卡与计划卡都写 `call_id` meta；
- `CardLocate` 的 pressed 参数从 `kind` 扩为 `kind, call_id`；
- 工具卡切到 Activity 页后：
  - 按宿主 `call_id` 或 `external_call_id` 查 `activity_lines`；
  - 命中则 `RichTextLabel::scroll_to_line(line_start)`；
  - 同时写 `focused_call` meta，供探针核对；
- 计划卡仍只切 Tasks 页，不做行滚动。

Activity 行格式：

```text
external_call_id（无则宿主 call_id）· tool · ok/failed · code · 耗时
args_preview
message
```

宿主 `call_id` 仍是唯一权威 ID；`external_call_id` 只用于把模型卡片和宿主轨迹对上，不参与审计、撤销或确认门。

## 实现

- `engine/modules/agent/agent_host.h/.cpp`
  - 新增 `Vector<Dictionary> recent_calls`（上限 64）与 `get_recent_calls()`；
  - `_finalize_tool_call()` 追加精简记录，去掉完整 `args`，写 `args_preview`、`at_ms`、`chat_id`、`external_call_id`；
  - `_call_tool_in_session()`、call_tool_ex() 透传 `external_call_id` / `chat_id`。
- `engine/modules/agent/llm/llm_agent.cpp`
  - `_call_tool()` 设置 `options["external_call_id"] = call.id`、`options["chat_id"] = chat_id`。
- `engine/modules/agent/ui/agent_dock.h/.cpp`
  - `activity_lines` 同时映射宿主 ID 与 external ID；
  - `_locate_card(kind, call_id)` 滚动并写 `focused_call`；
  - Activity 页按当前会话读取最近调用；
  - 刷新签名加入 `trace`、`cost`，保证同一调用完成后及时重绘。
- `tests/fixtures/g6-project/addons/g6_probe/plugin.gd`
  - 新增 `activity_call_id`、`card_locate_exact`、`activity_trace` 断言；
  - 从卡片 meta 取 `call_id`，点击定位后核对 Activity 文本包含该 ID、`focused_call` 等于该 ID。
- `tests/g6_workbench.py` 的 required 同步。

## 验证

构建：`module_agent` 增量编译 + editor 链接通过，日志 `docs/evidence/g111/build.log`。

G6 真机（headless，真 Workbench + mock SSE）：

```text
G6_RESULT=PASS
57 PASS / 0 FAIL
```

其中与 G111 直接相关的：

```text
G6_PASS=activity_tool
G6_PASS=activity_call_id
G6_PASS=card_locate_exact
G6_PASS=activity_trace
```

G6 同时覆盖五个 Tab、会话工具、键盘焦点、能力表、流式聊天、卡片详情和 Problems/Diff；完整日志 `docs/evidence/g111/g6-workbench.log`。

回归：`G72` 30/0、`G73` 57+17/0、`G75` 43/0、`G7` PASS，均在最终构建上通过。

## 边界

- `recent_calls` 是**进程内环形缓冲**，不写盘；重启后清空。
- 只记录真正进入 `_finalize_tool_call()` 的调用。`confirmation_required` 在宿主确认门前返回，要等批准/拒绝后的那次执行才入轨迹；纯参数错误、工具不可见也不会入轨迹。
- Activity 的行定位用 `RichTextLabel::get_line_count()` 记录起始行；headless 验证的是 `focused_call` meta 和文本包含 ID，不是“视口像素确实滚到了那一行”。真窗口的滚动手感仍需人工看一次。
- Activity 显示当前会话的调用；没有 `chat_id` 的宿主直接调用会出现在所有会话里，这是有意的兼容行为。
- `args_preview` 是截断后的 JSON 文本，不是可回放的完整参数；完整参数仍在审计/卡片详情里。
