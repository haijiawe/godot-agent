# 321 首个回合就把会话命名（g73 `persist_title`）

## 症状

`g73_chat.py` 84 项通过、1 项红：`G73_FAIL=persist_title`。探针新建一个标题为空的会话，问一句"g73 phase one"，然后读 `llm_state.chat_title`，拿到的还是占位标题"新会话"。用户在真实编辑器里看到的就是：聊了两轮，左栏和标题栏一直写着"新会话"。

## 根因

事件日志（G299 的 kernel event log）是消息的权威来源。只要会话带 journal，`LlmAgent::_append_message()` 就不再往 `ChatStore` 里写消息，只写事件；`persist_cache()` 只在会话切换（`agent_host.cpp` 7746 / 7768）和编辑器退出（`deinitialize` 1276–1280）时才把缓存落盘。也就是说：**标题这种"从首条消息派生"的字段，在整段会话生命周期里根本没有被人算过。** 空标题会一直空到用户手动改名或重启编辑器。

## 修法

- `ChatStore::auto_title_from_text(id, text)`：只有当标题仍是空、`New Chat`、`TTR("New Chat")` 或"新会话"时才生效，避免覆盖用户自己起的名字或导入的历史标题。文本先 `strip_edges()`，换行与连续空白折成单空格，截到 36 个字符，`_touch()` + `save()`，返回是否真的改过。
- `AgentHost::chat_store_auto_title(chat_id, text)`：包一层，改完 `chat_preferences_revision++`，让 dock 下一帧重画标题。
- `LlmAgent::_append_message()`：在 `role == "user" && !runtime_context` 的分支里调用它，条件还要求 `host != nullptr && !ephemeral && !chat_id.is_empty()`。运行时的编辑器快照（`runtime_context`）不算用户发言，不能拿它当标题。

## 验收

| 探针 | 结果 |
|---|---|
| `g73_chat` | PASS 12.3–14.2s（85 项，含 `persist_title`） |
| `g279_chat_recovery` | PASS 17.6s（会话恢复后标题不丢） |
| `g6_workbench` | PASS 6.2s |

## 踩坑

改 `_append_message` 时用 `Edit` 替换，`old_string` 覆盖不全，把旁边两段代码删了又补回来：

- `chat_store_approvals(chat_id, ...)` 的 `if/else` 函数体；
- `_append_message()` 里 `if (bool(p_message.get("steering", false)))` 那段判断。

教训：`Edit` 的 `old_string` 必须把要保留的上下文整段吃进去，改完立刻看函数体是否完整。