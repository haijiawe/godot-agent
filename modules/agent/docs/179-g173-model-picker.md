# G173 — 模型接入与模型选择分层

G172 把模型配置收成单页，但“设置”里仍然同时承担接入（提供商、地址、密钥）和日常选择（模型目录、切换模型）。G173 把两者拆开：

- **设置只负责接入**：提供商、协议、API 地址、密钥、默认模型摘要、`管理模型…`；
- **聊天输入框上方负责选择**：紧凑的 `模型：xxx ▾` 按钮，点开是带搜索的模型目录；
- **选择按会话保存**：每个会话记住自己的模型；新会话沿用最近一次选择或全局默认。

## 1. 设置页

`LLMSettings` 的“模型”页现在只保留接入控件：

```text
提供商 [OpenAI ▼]       协议 [OpenAI 兼容 ▼]
API 地址（基础地址或完整地址均可）
[http://127.0.0.1:3425/v1                          ]
对话请求：http://127.0.0.1:3425/v1/chat/completions
模型目录：http://127.0.0.1:3425/v1/models
API 密钥
[•••••••••••••••]
默认模型  workbuddy/deepseek-v4.1-flash   [管理模型…]
设置只负责接入；日常切换在聊天输入框上方，按会话生效。
```

`LLMModelList`、`LLMModelStatus`、`LLMFetchModels`、`LLMTestChat`、`LLMNewModel`、`LLMAddModelConfirm` 已移入同级的 `LLMModelsDialog`（`AcceptDialog`，560×480）。设置页的 `LLMDefaultModel` 只显示当前默认模型，`LLMManageModels` 打开管理器。

## 2. 聊天选择器

`AgentDock` 在 `ChatComposer` 上方新增 `ChatModelBar`：

```text
模型  [ 模型：workbuddy/deepseek-v4.1-flash  ▾ ]
```

点开后是 `ChatModelPopup`（`PopupPanel`，按按钮宽度、380 px 高）：

- `ChatModelSearch`：按模型 ID 子串实时过滤；
- `ChatModelList`：当前提供商的模型目录，当前模型高亮，固定 200 px 高并滚动；
- `ChatModelStatus`：显示当前会话模型与提供商；
- `ChatManageModels`：打开设置并直接进入模型管理器。

按钮在流式输出或等待批准时禁用，避免中途换模型导致请求与回包不一致。

## 3. 按会话保存

`ChatStore::Chat` 新增 `String model`，随 `_chat_public()` / `_chat_meta()` 输出，并从会话文件 `_load()`；长度上限 200 字符。

`AgentHost::llm_set_chat_model(chat_id, model)`：

1. 校验会话存在、模型非空、会话不处于 `streaming` / `waiting_approval`；
2. 写入 `ChatStore`；
3. 只重配目标聊天对应的 `LlmAgent`，不影响后台会话；
4. 更新 `llm_config_cache["model"]`，让新会话继承最近一次选择；
5. 调用 `_refresh_dock()` 刷新聊天区按钮。

`AgentHost::_llm_for_chat()` 先应用全局 `llm_config_cache`，再套用该会话的 `model` 覆盖；`llm_configure()` 在重配所有 agent 后重新套用各自会话模型，避免设置页保存默认模型时把已有会话的选择冲掉。

## 4. 窗口尺寸

`AcceptDialog` 和 `PopupPanel` 在 dock 内是嵌入子窗口，默认 `wrap_controls=true`。G173 首版管理器在 `popup_centered(560×520)` 后实际变成 560×1525，聊天弹窗变成 476×947：窗口在显示前按内容最小尺寸扩张，而内容 VBox 又被 AcceptDialog 拉伸，形成空白区。

修法：

- 两个窗口都 `set_wrap_controls(false)`，让 `popup_centered()` / `popup(Rect2i)` 的尺寸说了算；
- 管理器固定 `560×480`，内容最小 `520×410`，模型列表 190 px 高并滚动；
- 聊天弹窗固定 380 px 高，列表 200 px 高，管理按钮留在底部。

## 5. 节点表

| 区域 | 节点 |
|---|---|
| 设置页接入 | `LLMProvider`、`LLMProviderApiStyle`、`LLMProviderEndpoint`、`LLMEndpointHint`、`LLMProviderKey`、`LLMProviderKeyStatus`、`LLMKeyRequired`、`LLMProviderAdvanced`、`LLMRetryPolicy` |
| 设置页模型摘要 | `LLMDefaultModel`、`LLMManageModels` |
| 模型管理器 | `LLMModelsDialog`、`LLMModelList`、`LLMModelStatus`、`LLMFetchModels`、`LLMTestChat`、`LLMNewModel`、`LLMAddModelConfirm` |
| 聊天选择 | `ChatModelBar`、`ChatModelButton`、`ChatModelPopup`、`ChatModelSearch`、`ChatModelList`、`ChatModelStatus`、`ChatManageModels` |

## 6. 验收

| 项 | 结果 |
|---|---|
| 引擎构建（`module_agenthost_enabled=no module_agent_enabled=yes`） | `BUILD_EXIT=0` |
| `tests/g173_chat_model_picker.py` | 39 个 UI marker + 2 个 models capture，`G173_FAILURES=0` / `G173_RESULT=PASS` |
| G171/G172 提供商回归 | `G171_FAILURES=0` / `G171_RESULT=PASS`（模型控件改为从 `LLMModelsDialog` 取，先点“管理模型”） |
| 截图尺寸 | 设置 760×760；管理器 560×480；聊天选择器 476×380 |
| 会话隔离 | 两个会话分别设 `g173-model-b` / `g173-model-c`，`llm_chats()` 元数据与按钮各自正确 |
| 新会话继承 | 选择 `g173-model-c` 后新建会话，默认模型为 `g173-model-c` |

证据：

- `docs/evidence/g173/settings-model-access.png`
- `docs/evidence/g173/models-manager.png`
- `docs/evidence/g173/chat-model-picker.png`
- `docs/evidence/g173/chat-model-picker.log`
- `docs/evidence/g173/g171-provider-regression.png`
- `docs/evidence/g173/provider-settings.log`

## 7. 已知边界

- 选择器只列**当前提供商**的目录；跨提供商换模型要先在设置里切提供商。
- 还没有“最近使用 / 收藏”分组；当前模型高亮，搜索覆盖全部目录。
- 模型管理器中的“获取模型”依赖服务端 `/models`；不支持该接口时保留内置/手动目录。
- `LLMModelsDialog` 是嵌入子窗口，截图时需单独截窗口，不会出现在编辑器整窗截图里。
