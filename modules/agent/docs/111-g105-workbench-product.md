# G105：把 Workbench 从“能看”补到“能日常用”

G104 之后做了一次前后端产品审计。结论不是“工具不够”，而是 Agent 产品层不完整：会话切换的提示与实际 busy 行为相反、按钮不可 Tab 聚焦、会话不能重命名/删除/搜索、卡片只能看不能查。G105 只修前端 P0，**不新增产品工具**，工具面仍是 **117 个工具 / 12 个能力位**。

## 1. 会话 busy：文案、控件与后端一致

`AgentHost::llm_select_chat()` / `llm_new_chat()` 在 `llm->is_busy()` 时返回 `busy`，但旧 tooltip 写的是“切换不会中断正在运行的模型请求”，用户会以为可以切。G105 改成真实语义：

- tooltip：模型运行时暂不可切换或新建，结束或取消本轮后可用；
- `_render_chat()` 计算 `busy = phase == "streaming" || phase == "waiting_approval"`；
- busy 时同步禁用 `ChatSelect`、`ChatReset`、`ChatDelete`；`ChatSend` 禁用、`ChatCancel` 启用保持不变。

这不是多会话后台运行。多会话并行仍在后端 P1，当前只保证 UI 不承诺做不到的事。

## 2. 键盘可达性

所有原先显式 `Control::FOCUS_NONE` 的按钮改为 `FOCUS_ALL`：

```text
ContextToggle、ChatRawToggle、ApprovalAllow/Reject、
ChatSend/Cancel/Reset/Settings、ProblemsScan、DiffPreview/Accept/Reject
```

G6 断言这些按钮的 `focus_mode` 都是 `FOCUS_ALL`，并真实点击重命名/删除/搜索按钮。边界：这是控件级可达性，不是 OS 级 Tab 遍历录屏；后者仍缺。

## 3. 会话重命名、删除、搜索

### 3.1 ChatStore

新增：

```cpp
bool rename_chat(const String &p_id, const String &p_title);
bool delete_chat(const String &p_id);
String title_of(const String &p_id) const;
```

- 重命名 trim、去换行、空标题回退“新会话”、最多 48 字符，`_touch` 后 `save()`；
- 删除拒绝删最后一个会话；删除活动会话自动选删除后的 `chats[0]`；删除非活动会话保持原活动会话；都会 `save()`；
- `title_of()` 给 `AgentHost` 返回准确标题。

### 3.2 AgentHost API

新增并 `ClassDB::bind_method`：

```text
llm_rename_chat(chat_id, title)
llm_delete_chat(chat_id)
```

删除在 LLM busy 时返回 `busy`；会话不存在返回 `not_found`；最后一个会话返回 `precondition_failed`。删除活动会话后重新 `load_messages(chat_store.active_messages())`。

### 3.3 Workbench

新增 `ChatSessionTools` 行：

- `ChatSearch`：按标题过滤，大小写不敏感；**当前活动会话即使不匹配也保留**，避免搜索时看不见下一轮会写到哪个会话；
- `ChatRename`：打开 `ChatRenameDialog`，`ChatRenameInput` 支持回车提交，确认后调 `llm_rename_chat` 并刷新下拉；
- `ChatDelete`：打开 `ChatDeleteDialog`，确认后调 `llm_delete_chat`；至少保留一个会话的边界在 UI 和 API 两层都存在。

`refresh()` 的签名加入 `JSON::stringify(host->llm_chats())`，外部 API 改标题/删会话也会触发 Workbench 重绘，不再只依赖 `chat_id` 变化。

## 4. 卡片可点击查看与定位

### 4.1 详情

每张卡片标题行新增 `CardDetailsN` 按钮：

- 打开 `CardDetailsDialog`，`CardDetailsText` 显示类型、状态、工具、`call_id`、完整参数 JSON 和完整内容；
- 文本可选择，关闭按钮为“关闭”；
- 没有把整张 `PanelContainer` 变成按钮，避免破坏正文文本选择；点击入口是标题行按钮。

### 4.2 定位

`CardLocateN` 只给 plan/tool 卡片：

- plan → Tasks 页（tab 1）；
- tool → Activity 页（tab 2）。

这是**页级定位**，不是滚动到具体步骤或某条工具结果；精确行定位仍待后续。

### 4.3 流式文本补洞

`ChatPresentation::build()` 只从已提交 messages 构建卡片，流式中的 assistant delta 不在历史里。卡片视图成为默认后，用户会在流式阶段看不到任何文字。

`_render_chat()` 在 `phase == "streaming"` 且 `assistant_text` 非空时，追加一张临时 `message` 卡：

```text
kind=message role=assistant title=Agent · 流式 status=streaming
```

结束后这张卡消失，由提交后的正式卡片接管。`chat_view` 原文仍保留流式文本。

## 5. 验收

```powershell
D:\Dev\Python315\python.exe tools/check.py
# 117 tools, 12 capabilities; 128 Python files; checks: OK

D:\Dev\Python315\python.exe tests\g6_workbench.py --timeout 240
# G6_PASS=48  G6_FAILURES=0  G6_RESULT=PASS

D:\Dev\Python315\python.exe tests\g6_workbench.py --headful --timeout 240
# G6_PASS=48  G6_FAILURES=0  G6_RESULT=PASS

D:\Dev\Python315\python.exe tests\g73_chat.py --timeout 240
# phase one 22/0, phase two 15/0, 两进程重启后重命名/删除持久化成立

D:\Dev\Python315\python.exe tests\g75_cards.py --timeout 240
# G75_PASS=43  G75_FAILURES=0
```

证据：

```text
docs/evidence/g105/build.log                 增量构建 up to date
docs/evidence/g105/check.txt                 117/12 + 128 文件
docs/evidence/g105/g6-workbench.log          headless 48/0
docs/evidence/g105/g6-workbench-headful.log  headful 48/0
docs/evidence/g105/g73-phase-one.log         22/0
docs/evidence/g105/g73-phase-two.log         15/0
docs/evidence/g105/g75-cards.log             43/0
```

### 5.1 headful 复现到的一处测试时序

第一次 headful 只有 `chat_live_text` 失败，同时流式文本为空。根因是 G6 mock 每 0.06s 一个 delta，整个流式窗口短于 headful 下 UI 的刷新节拍；headless 恰好能抓到。把 mock 间隔调到 0.12s 后 headful 48/48，产品侧没有改流式协议。这个失败说明：**流式 UI 测试必须给足刷新窗口，不能把“没抓到帧”当成产品没显示**。

另有一个实际 UI 状态 bug：搜索框的 `text_changed` 只重绘会话列表，旧实现会在这里按“会话数”重设删除按钮，模型忙时会把删除按钮重新启用。现在删除按钮只在 `_render_chat()` 统一按 `busy || chat_count <= 1` 更新，G6 用 `chat_delete_busy_search` 在流式期间输入过滤词回归。

headful 日志仍有非致命的 `Texture dimensions exceed device maximum` / `RichTextLabel::add_image` 噪声；不影响 48 项断言，也未作为本里程碑的验收项。

## 6. 边界

- 没有实现多会话后台并行；busy 时仍不能切换/新建/删除。
- 没有把 `llm_rename_chat` / `llm_delete_chat` 暴露到外部 NDJSON 桥；当前只给原生 Workbench。
- 卡片定位只到页级，没有精确滚动到步骤或工具行。
- 键盘可达性没有 OS 级 Tab 遍历证据。
- 没有新增产品工具，`117 / 12` 不变。

## 7. 文件

| 文件 | 作用 |
|---|---|
| `engine/modules/agent/llm/chat_store.{h,cpp}` | `rename_chat` / `delete_chat` / `title_of` |
| `engine/modules/agent/agent_host.{h,cpp}` | `llm_rename_chat` / `llm_delete_chat` 与 ClassDB 绑定 |
| `engine/modules/agent/ui/agent_dock.{h,cpp}` | busy 语义、焦点、会话工具行、重命名/删除对话框、卡片详情/定位、流式临时卡 |
| `tests/fixtures/g6-project/addons/g6_probe/plugin.gd` | 48 项 Workbench 探针与真实 UI 路径 |
| `tests/g6_workbench.py` | 检查清单、headful 选项、0.12s mock 节拍 |
| `tests/fixtures/g73-project/addons/g73_probe/plugin.gd` | 重命名/删除跨进程持久化探针 |
| `tests/g73_chat.py` | phase one/two 期望 |
| `docs/evidence/g105/*` | 构建、检查、G6/G73/G75 日志 |
