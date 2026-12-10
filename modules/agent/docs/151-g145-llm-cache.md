# G145 引擎内 LLM 精确响应缓存

> 状态：**完成（本机真机验收）**。G145 给引擎内 LLM 循环加一层显式开启的、按完整请求体精确匹配的响应缓存。只缓存“没有工具调用、没有图片、没有工具结果历史”的最终回答；命中时不发 HTTP，但仍走一次正常的完成路径，因此消息、trace、成本与 UI 行为保持一致。

## 1. 问题

G5 之后，每次 `llm_ask` 都会重新发一次 HTTP。对于确定性的重复问题（同一 endpoint、同一模型、同一上下文、同一组工具 schema）会重复消耗 prompt/completion token。直接按 prompt 字符串缓存又不安全：

- 工具调用会改场景/资源，缓存命中会跳过工具副作用；
- 视觉请求的图片内容可能过期；
- 工具结果消息里的 `call_id`、场景状态会变化，不能把带工具历史的回答当成稳定结果；
- 缓存命中如果伪装成一次普通流式响应，容易让 `poll()`、trace、成本与 Workbench 状态错位。

## 2. 实现

### 2.1 缓存对象与 key

新增 `engine/modules/agent/llm/llm_cache.{h,cpp}`：

- `LlmResponseCache` 由 `AgentHost` 持有一个实例，所有 `LlmAgent` 共用；
- key = `SHA-256(endpoint + "\n" + SHA-256(api_key) + "\n" + HTTP body)`；
- HTTP body 由 `build_chat_request()` 生成，已经包含 model、messages、tools、max_tokens 等全部请求字段；
- 条目保存 `text`、`finish_reason`、`prompt_tokens`、`completion_tokens`、`created_ms`；
- LRU：命中刷新最近使用顺序，超额淘汰最久未使用；`ttl_sec=0` 表示不过期；`max_entries=0` 表示不存；
- 进程内内存缓存，不落盘、不跨进程；主线程访问，无锁。

### 2.2 配置

`LlmConfig` 新增：

```text
cache_enabled=false
cache_ttl_sec=300
cache_max_entries=32
```

`llm_configure` 接受同名字段；`llm_describe` 回显。`EditorSettings` 对应：

```text
agent/llm/cache_enabled
agent/llm/cache_ttl_sec
agent/llm/cache_max_entries
```

Workbench 设置面板新增复选框、TTL/条数输入、缓存统计文本与“清空响应缓存”按钮；设置对话框高度从 780 调到 940 以容纳新增控件。

### 2.3 命中与写入条件

`LlmAgent::_start_request()` 在构建完 body 后计算 key。只有同时满足以下条件才查询：

- `cache_enabled=true` 且 `cache_max_entries>0`；
- 本次请求没有发送图片（`images_sent_last==0`）；
- `request_messages` 中没有 `role=tool`（即这一轮没有工具结果历史）。

命中时：

- 不调用 `stream.begin()`；
- 恢复 `assistant_text` / `finish_reason`；
- 设置 `cache_hit_pending=true`、`cache_hit_last=true`；
- 设置 `phase=STREAMING`，让 `ask()` 仍返回 `cached=true`、`phase=streaming`；
- `poll()` 在下一帧先看到 `cache_hit_pending`，直接走 `_finish_stream()`，完成正常的 assistant 消息追加与 trace 收尾。

只有同时满足以下条件才写入：

- 正常完成且没有 tool calls；
- 没有工具结果历史；
- 没有图片；
- `assistant_text` 非空；
- `finish_reason` 为空或 `stop`；
- 当前请求有有效 key。

因此带工具调用的轮次、带工具结果历史的最终回答、视觉请求都不会写入缓存。

### 2.4 trace / 成本 / 状态

每条 trace 新增：

```text
cache_hit: bool
saved_prompt_tokens: int
saved_completion_tokens: int
```

缓存命中时本次实际 `prompt_tokens` / `completion_tokens` 不增加，`cost_usd` 为 0；被节省的 token 记在 `saved_*`。trace 的 `status` 为 `cache_hit`，`finish_reason` 保留原回答的结束原因。

`llm_state` 新增：

```text
cache_enabled / cache_ttl_sec / cache_max_entries
cache_hit_last / cache_saved_prompt_tokens / cache_saved_completion_tokens
cache: { entries, hits, misses, stores, evictions, expired }
```

### 2.5 清空与统计

- `AgentHost::llm_cache_stats()` / `llm_cache_clear()` 已绑定到 `AgentHost`；
- `agent/ui_command` 新增 `action="llm_cache_stats"` 与 `action="clear_llm_cache"`；
- 清空会同时把统计计数归零。

## 3. 验收

`tests/g145_llm_cache.py` + `tests/fixtures/g145-project`（标准库 mock SSE + 编辑器 probe）：

1. 开缓存，问 `cache probe alpha`：HTTP 1 次，写入 1 条，`cache_hit_last=false`，成本非 0；
2. `llm_reset` 后同一请求：HTTP 仍 1 次，回答文本完全相同，`cache_hit_last=true`，`cache.hits>=1`；
3. trace 最后一条 `status=cache_hit`、`cache_hit=true`、`saved_prompt_tokens>0`，本次成本 0；
4. 关闭缓存后同一请求：HTTP 增加，回答变化，未命中；
5. TTL=1 秒，等待 1.2 秒后同一请求过期未命中，`cache.expired>=1`；
6. `cache_max_entries=2`，清空后问 alpha/beta/gamma：`entries=2`、`evictions>=1`；再问 alpha 已被淘汰，未命中；
7. 工具轮：第一次工具调用 + 最终回答不写入缓存（`stores=0`），第二次同一请求仍执行工具、回答变化、未命中；
8. `clear_llm_cache` 返回 `entries=0`、`hits=0`。

结果：

```text
G145_HTTP_REQUESTS=11
G145_PASS=41
G145_FAILURES=0
G145_RESULT=PASS
```

请求数 11 与预期一致：alpha 首次 1、命中 0、关闭 1、过期 1、淘汰测试 4、工具两轮 4。

回归：

- G5 LLM 循环：`G5_RESULT=PASS`；
- G99 视觉：`G99_REQUESTS=9 MAX_IMAGES=2 PHASES=budget,multi,never,turn`、`G99_RESULT=PASS`；
- G7 外部桥（含 G136/G137/G138）：`G7_RESULT=PASS`；
- G128 Workbench 设置面板：`G128_RESULT=PASS`（新增缓存控件后设置保存/回读仍正常）；
- `tools/check.py`：117 tools / 12 capabilities / 146 Python files，全 OK。

日志：`docs/evidence/g145/`（`build.log`、`build-full.log`、`g145.txt`、`g5.txt`、`g99.txt`、`g7.txt`、`g128.txt`、`check.txt`）。

## 4. 边界

- 精确匹配不是语义缓存：`chat_title`、`project_root`、可见工具数、场景快照等进入 system 上下文后会改变 body，从而 miss；换会话标题也会 miss。
- 只存在内存，重启即清空；没有跨进程/跨项目共享，也没有磁盘配额。
- 带 `role=tool` 的请求一律不读不写缓存，避免工具副作用被跳过或工具派生结果过期。
- 视觉请求不缓存；`images_sent_last>0` 直接跳过。
- 命中仍会追加一条 assistant 消息到当前会话，但不调用工具、不发 HTTP、不计实际 token 成本。
- 缓存统计是共享的（所有会话/Agent 共用同一个 `LlmResponseCache`）；`cache_hit_last` / `saved_*` 是每个 `LlmAgent` 最近一次请求的视图。
- `clear_llm_cache` 只清缓存与统计，不改模型配置，也不取消正在进行的请求。
