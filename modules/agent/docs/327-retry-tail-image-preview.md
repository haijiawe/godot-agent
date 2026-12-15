# 327 重试链的两个真 bug、工具结果 JSON 截断、工具组里的图片预览

本轮起点是 `g132_tool_retry` 唯一一条红（`button_present`），收尾时跑出一条更深的链：探针红 → 两个产品 bug → 图片预览在工具组里消失。三处都是产品问题，不是探针挑刺。

## 1. 重试之后旧答复还排在工具结果后面

`g132` 的 `*_retry_text` 五条红，失败形状一致：重试成功、工具也真的重跑了，但对话里最终显示的还是**上一次的失败结论**。

开 `AGENT_DEBUG_RETRY` 打印消息序列，重试前的形状是：

```
[0 system] [1 user] [2 user] [3 assistant(tool_calls)] [4 tool "ok:false"] [5 assistant "G132_FAILED_AS_EXPECTED"]
```

`retry_failed_tools()` 用 `retry_result_slots` 把 slot 4 原位替换成新结果，slot 5 那段旧的收尾答复原封不动留在后面。续轮请求因此**以 assistant 结尾**，模型看到的是自己上一轮的结论，于是又把旧文案重复一遍。

修法（`llm/llm_agent.cpp`）：

- `retry_failed_tools()`：算出槽位后取 `max(slot)+1` 截断 `messages`，把旧答复尾巴一并丢掉（顺带打 `AGENT_RETRY dropped_stale_tail`）。
- `retry_tool()`（带改参的单条重试）：`remove_at(result_index)` 之前先 `messages.resize(result_index + 1)`，让新结果成为最后一条。

## 2. 上下文预算把工具结果截成非法 JSON

mock 侧抓到 `JSONDecodeError('Expecting property name enclosed in double quotes: line 1 column 241 (char 240)')`，raw 尾部是 `…`。

来源是 `ContextBuilder::build()`：预算不够时对最新 unit 调 `_truncate_unit(..., MAX(240, ...))`，把 tool 消息内容按字符硬切再加省略号。工具结果是结构化 JSON，硬切之后既不是合法 JSON，也不再是能读的文本——模型这一侧拿到的是一个坏对象。

修法（`llm/context_builder.cpp`）：`_truncate_unit()` 里若 `role == "tool"` 且内容能解析成 JSON 对象，改成下发一个合法小信封：

```json
{"ok": true, "code": "...", "truncated": true, "original_chars": 4096,
 "note": "result clipped to fit the context budget", "preview": "..."}
```

`preview` 走 `_shorten(text, MAX(64, p_max_chars - 160))`，保证信封本身不超预算；解析不成对象才退回原来的纯文本截断。

## 3. 图片预览在工具组里整体消失

`g130_image_preview` 唯一一条红：`image_preview` 找不到 `CardImage*` 的 `TextureButton`，但 `image_card` / `image_card_path` / `image_details` 三条都绿——数据层有 `image_path`，界面就是没有缩略图。

原因是卡片渲染路径改了：现在每个 tool 卡都进 `_render_tool_group()`，而缩略图只在旧的独立卡片分支里创建（`ui/agent_dock.cpp`）。也就是说**分组上线之后，工具产出的截图在对话里不再有预览**，只能从 `Card Details` 里看。

修法：在工具组逐行渲染里补同样的缩略图（`CardImage<index>`、240×135、点击开详情对话框），并且放在 `expanded` 分支内——组默认折叠时行本身也不存在，行为与行/详情行一致。`g140_preview_cache` 同样受影响，一并转绿。

## 4. 探针侧的四处修正

- `g132`：`_wait_tool_retry()` 增加 `stale_text` 参数（等 `tool_call_count` 到位**且** `assistant_text` 变化），因为重跑结果先到、续轮模型的答复后到；`edit_invalid_json` 断言接受 `parse`/`解析`（对话框实际文案是 `Failed to parse arguments: ...`）。
- `g132`：`button_present` 接受两种重试入口——单条失败走组头 `ToolGroupRetry`，多条失败才逐行建 `CardToolRetry`。
- `g211`：六条红全是文案漂移（`Steps` / `Collapse` / `View all` 翻译），改双语文案数组判定。
- `g130`/`g140`：图片预览要先展开运行行才存在，探针改成先找、找不到就点最新一个 `ToolGroupToggle` 再找；两处共用 `_find_image_preview()`。

`g126_plan_repair` 的 mock 侧改成只在解析失败时打 `G126_MOCK_TOOL_INVALID_JSON`（就是它抓到了第 2 条）；调试用的 `AGENT_DEBUG_RETRY` 打印按 env 门控保留，与既有 `AGENT_DEBUG_STEPS` 同风格。

## 验收

| 探针 | 结果 |
| --- | --- |
| `g132_tool_retry` | PASS 5.0s（修复前 5 条红） |
| `g130_image_preview` | PASS 4.5s（修复前 1 条红） |
| `g140_preview_cache` | PASS 4.2s |
| `g126_plan_repair` | PASS 12.0s |
| `g200_review_diff` | PASS 4.2s |
| `g201_tool_group` | PASS 4.1s |
| `g211_workbench_data` | PASS 6.6s |
| `g74_plan` / `g75_cards` | PASS 4.5s / 4.5s |
| `tools/check.py` | 7/7 OK（173 工具 / 25 岗 / 13 playbook / 49 skill / 278 py） |

## 教训

- 探针报"重试后文案不对"，第一反应容易去改断言；这次把消息序列打出来，才看清是**消息顺序**错了——`retry` 只换了结果槽，没管槽后面的旧答复。
- 任何对 tool 结果做"截断"的代码都在制造非法 JSON。截断结构化内容要么走信封，要么别动。
- 卡片渲染分叉（独立卡片 vs 工具组）是这类回归的固定来源：新路径上线时要按"字段清单"对齐，`image_path` 就是漏掉的那一个。