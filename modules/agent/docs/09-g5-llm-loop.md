# G5：引擎内 LLM Agent 循环

目标：在编辑器进程内完成「自然语言 → 流式模型 → 工具调用 → 回读结果 → 继续/收尾」的闭环，不依赖外部控制面，也不把密钥写进仓库。

## 1. 边界

| 归属 | 内容 |
|---|---|
| `llm/llm_stream.*` | 非阻塞 `HTTPClient` 发 HTTPS POST，按帧读 SSE；只有这一层碰网络 |
| `llm/llm_protocol.*` | 纯函数：请求体、工具名映射、分片拼接、工具结果文本 |
| `llm/llm_agent.*` | 单请求状态机、工具循环、上下文裁剪、瞬时失败重试 |
| `AgentHost` | 生命周期、GDScript API、默认会话 |
| `control-plane` | v2 不引入；外部编排不是本阶段的验收前提 |

模型配置由 `AgentHost.llm_configure()` 注入。`describe()` / `state()` 永不回显 `api_key`，只回 `key_set`。

## 2. 状态机

```
IDLE --ask--> STREAMING --无工具调用--> DONE
                    |--有工具调用--> 执行工具 --> STREAMING（下一轮）
                    |--流失败且无正文/工具--> STREAMING（只重试 1 次）
                    |--流失败--> FAILED
STREAMING --cancel--> IDLE
```

- `max_steps` 默认 8；达到上限停在 `done`，`status=max_steps`，已产生的正文保留。
- `auto_continue=false` 时首轮结束即停，便于人工逐步确认。
- 流失败只在「尚无 assistant 正文且尚无工具调用」时自动重试一次，避免重复执行已提交的写操作。

## 3. 工具循环

1. 请求体强制 `stream:true` + `stream_options.include_usage=true`；只有存在工具时才发 `tools` / `tool_choice:auto`。
2. `LlmToolCallAccumulator` 按 `index` 拼接 `function.arguments` 分片，容忍空串与乱序。
3. 一轮结束后先追加 `assistant(tool_calls)`，再逐个执行：
   - `host->call_tool_ex(session_id, tool, args, {dry_run:false, timeout_ms:600000})`
   - 结果转紧凑 JSON，单条上限 6000 字符，剥掉 `data.base64`（截图不能塞回上下文）
   - 追加 `role=tool, tool_call_id=...`
4. 工具名对 OpenAI 用 `.`→`_`；反向不靠字符串反推，按当前会话工具表扫描，避免 `editor_ui_selection_get` 这类不可逆命名。
5. 工具失败不终止循环：错误文本照常回给模型，模型可以换参数或换工具。

## 4. 上下文

- G5 最初是“system + 最近 24 条”的硬裁剪；G73b 已改为 `ContextBuilder`：按 user 回合整组保留，按 token 预算从最旧回合丢弃，最新 user 回合即使超预算也截断保留。详见 [79-g73b-context.md](79-g73b-context.md)。
- `history()` 返回完整消息数组供 UI 与测试读取；每次 HTTP 请求用构建副本，不回写历史。
- `state()` 回计数、当前正文与 `context/plan` 摘要，避免每次刷新都复制大数组。

## 5. API

| 方法 | 说明 |
|---|---|
| `llm_configure(options)` | `endpoint/api_key/model/max_steps/max_tokens/timeout_sec/vision_mode/max_images_per_step/auto_continue` |
| `llm_describe()` | 配置摘要（`key_set`，无 key） |
| `llm_ask(prompt, session_id="")` | 异步启动；busy 返回 `code=busy` |
| `llm_retry()` | 从最后一条 user 消息重试：丢弃该 user 之后的失败轮，重新 `ask`；busy/无 user 返回结构化错误 |
| `llm_state()` | `phase/status/last_error/assistant_text/step_count/retry_count/tool_call_count/tokens/...`；G133 起含 `resources` |
| `llm_cancel()` | 取消当前流，保留已产生的消息 |
| `llm_history()` | 消息数组 |
| `llm_reset()` | 清空消息与计数 |

## 6. 验收

`tests/g5_llm.py` 用标准库 `ThreadingHTTPServer` 起本地 OpenAI 兼容 SSE 端点，编辑器以 `--editor --headless --agent-allow-danger` 启动，GDScript 探针跑 10 个任务：

1. 读 `project.godot`（1 次 `workspace_read`）
2. 不调工具，数可见工具（0 次）
3. 查询 `g5_scene.tscn`（1 次 `scene_query`）
4. 诊断 `g5_bad.gd`（1 次 `workspace_diagnostics`）
5. 搜索 `G5_NEEDLE_42`（1 次 `workspace_search`）
6. 列 `g5_symbols.gd` 符号（1 次 `workspace_symbols`）
7. 先读再搜（2 次工具）
8. 调不存在的工具再恢复（0 次真实工具）
9. 不调工具答 2+2（0 次）
10. 读 `g5_bad.gd` 报告（1 次）

每个任务检查 5 项：`ask` 成功、循环结束、`phase=done`、`tool_call_count` 精确等于预期、正文含标记。另有 1 个瞬时失败重试用例：mock 第一次回错误帧，第二次回正文，断言 `retry_count=1` 且最终 `done`。

最近一轮结果：

| 项 | 值 |
|---|---|
| 日志 | `%TEMP%\g5-llm-zy8zkhs7\g5.log` |
| 断言 | 52 项 PASS（10 任务 × 5 + 2 个启动检查） |
| 重试 | `G5_PASS=transient_retry` |
| 失败 | `G5_FAILURES=0` |
| 结论 | `G5_RESULT=PASS` |

构建：`%TEMP%\agent-build-g5-2.log`，`BUILD_EXIT=0`，50 秒增量链接。

## 7. 已知边界

- 本轮用确定性 mock SSE 验收协议与循环，**没有真实外部模型凭据**，因此不能声称「10 个真实模型任务」通过。真实模型只需把 `endpoint/model/api_key` 换掉，循环路径相同；`vision_mode` 与图片发送已在 G99 接通（视觉开启时模型调用截图自动补 `include_image`，工具结果里的截图/预览图转请求级 `image_url`，多图按 `max_images_per_step` 入队裁剪，见 [104-g99-llm-vision.md](104-g99-llm-vision.md)），G5 本身仍只验收文本工具循环。
- 工具在主线程同步执行；长工具（全项目导入、批量 patch）会占用一帧以上。UI 侧仍是异步流，不会卡在等模型上。
- 配置目前只在内存；持久化与 Workbench 设置面板归 G6。
