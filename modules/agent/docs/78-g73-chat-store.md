# G73a：可持久化、可切换的会话

> 解决的问题：关掉编辑器后聊天记录全丢，Workbench“新会话”只是清空内存，
> 不能回到上一轮任务。G73a 只做**会话与持久化**；上下文构建与 token 预算留给 G73b。

## 1. 存储

| 项 | 值 |
|---|---|
| 路径 | G279 起为 `user://agent_chats_<sha256(工程身份)[0..12]>.json`；工程身份优先 `.agent/project_id`，旧版 path-hash 文件首次启动自动迁移 |
| 隔离 | 按工程身份隔离；移动工程不再丢历史（G279，见 [279](279-chat-store-recovery.md)） |
| 结构 | `version / project_root / project_identity / active_id / counter / chats[]` |
| 单会话 | `id / title / model / roles / created / updated / messages[] / approvals[] / tool_preferences / team` |
| 上限 | G279 起 100 个会话（超出先归档）、单会话 500 条消息；主文件原子写 + `.bak` |
| 时间 | Unix 毫秒；`updated` 用于排序/展示 |

`messages` 直接使用 OpenAI-compatible 消息格式。落盘前做四件事：

1. 会话末尾不完整的 assistant `tool_calls` / tool 结果整组裁掉，避免重启后消息序列非法；
2. 末尾没有回答的 user 消息不落盘（下一轮成功后再落）；
3. 内联图片（`data:` / `image_url`）与超长文本截断，单条文本上限 160000 字符；
4. 超过 200 条时保留 system 与最近消息，且不把 tool 结果留在没有 assistant 调用的位置。

## 2. 后端 API

| API | 语义 |
|---|---|
| `llm_chats()` | `ok / active_id / active_title / chats[] / path`；`chats[]` 只含元信息，不含正文 |
| `llm_new_chat(title="")` | 新建会话并设为 active；LLM busy 时拒绝；空标题首条用户消息自动命名 |
| `llm_select_chat(chat_id)` | 切换会话并载入历史；LLM busy 时拒绝 |
| `llm_reset()` | 保持旧语义：清空**当前**会话消息（测试/脚本用）；Workbench 的“新会话”已改走 `llm_new_chat` |
| `llm_history()` | 仍返回当前内存中的完整消息，UI 不需要理解存储格式 |

`ChatStore` 只依赖 `FileAccess/JSON/Time`，不依赖 LLM、AgentHost 或 UI。
`AgentHost::initialize()` 先建 store，再让 `LlmAgent` 载入 active 会话；因此编辑器一打开
就能在 Chat 页看到上次记录，不需要先发一次请求。

## 3. 前端

| 控件 | 行为 |
|---|---|
| `ChatSelect` | 会话下拉；显示标题与 `ChatStore` 顺序；切换调用 `llm_select_chat` |
| `ChatReset`（文案“新会话”） | 调用 `llm_new_chat`，不再只清 RichTextLabel |
| 聊天流 | 复用 `llm_history()` 渲染；恢复的会话与实时会话同一套渲染路径 |
| 刷新 | `refresh()` 的签名加入 `chat_id`；会话列表单独做签名，避免每帧重建下拉 |

## 4. 验收

`tests/g73_chat.py` 启**两个**编辑器进程，共用同一个临时工程与 mock SSE：

| 阶段 | 断言 |
|---|---|
| phase one | 初始有会话；新建/命名/两轮对话；两个会话互相切换；历史正文命中；store 文件存在 |
| phase two | 重启后会话数恢复；按标题找到两个会话；切换后历史正文命中；`ChatSelect` 至少 3 项且标题可见 |

最近结果：`G73_RESULT=PASS`；phase one 16 项、phase two 11 项，均 `G73_FAILURES=0`。
日志：`%TEMP%\g73-chat-bhg9r0ox\g73-phase-one.log`、`%TEMP%\g73-chat-bhg9r0ox\g73-phase-two.log`；
构建：`%TEMP%\v2-g73-build-7.log`。G5 / G6 / G72 回归均 PASS（G6 现 29 项，含 `chat_sessions`）。

## 5. 边界与下一步

- 没有“重命名 / 删除 / 搜索会话”；当前只按新建时间/文件顺序展示。
- 上下文构建器与 token 预算已由 G73b 补齐（见 `docs/79`）；本文件只描述 G73a 的会话存储。
- 每次完整消息追加都全量重写 JSON；会话很长时会变慢，后续做增量/延迟持久化。
- 不做跨工程同步；`user://` 文件不进入项目、不写 `res://`。
- 不做会话内分支/回滚；用户要“从某条重新开始”时新建会话。
