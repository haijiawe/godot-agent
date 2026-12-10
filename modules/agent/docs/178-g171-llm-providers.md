# G171/G172 — 模型提供商目录与模型配置重构

> 当前 UI 已被 G173 分层：设置页只保留接入，模型目录移到 `LLMModelsDialog`，日常切换在聊天输入框上方。本文第 2 节描述的是 G172 单页形态，作为历史记录保留；现行行为见 [179-g173-model-picker.md](179-g173-model-picker.md)。

G170 的设置窗按“接口地址 + 模型名 + 密钥”自由填写；G171 先把“模型”页改成提供商目录。G172 在真机验收时发现一个结构性问题：设置里的 `agent/llm/endpoint` 本来是基础地址（例如本机 Magpie 的 `http://127.0.0.1:3425/v1`），请求层却把它当完整对话地址直接 POST，结果打到 `/v1` 返回 404。G172 因此重做模型配置：**地址只保存一份基础值，对话/模型目录路径由协议推导；UI 收成单页，并在保存前允许真实测试对话。**

## 1. 端点模型

`engine/modules/agent/llm/llm_providers.{h,cpp}` 新增三个纯函数：

| 函数 | 作用 | 示例 |
|---|---|---|
| `llm_endpoint_base(value)` | 剥掉 `/chat/completions`、`/completions`、`/messages`、`/responses`、`/models`，保留 `/v1`、`/v1beta/openai` 等前缀 | `https://api.deepseek.com/chat/completions` → `https://api.deepseek.com` |
| `llm_chat_endpoint(base, style)` | OpenAI 兼容补 `/chat/completions`；Anthropic 补 `/messages` | `https://api.anthropic.com/v1` → `https://api.anthropic.com/v1/messages` |
| `llm_models_endpoint(base)` | 补 `/models` | `http://127.0.0.1:3425/v1` → `http://127.0.0.1:3425/v1/models` |

`LlmAgent::configure()` 在末尾统一执行 `config.endpoint = llm_chat_endpoint(config.endpoint, config.api_style)`，所以：

- 旧配置、外部 `llm_configure` 或用户粘贴的基础地址都会自动补全；
- `describe().endpoint` 始终是**完整对话地址**，请求层不再二次猜测；
- 设置页保存的 `agent/llm/endpoint` 也是完整地址，重新打开时用 `llm_endpoint_base()` 还原成基础地址显示；
- `infer_llm_provider_id()` 按规范化后的 base 比较，旧配置仍能反推出提供商。

## 2. 设置 UI（G172 单页）

设置窗标题为“模型配置”，`模型` 页不再分“第三方 / 自定义”双层页签：

```text
提供商 [Anthropic ▼]   协议 [Anthropic Messages ▼]
API 地址（基础地址或完整地址均可）
[http://127.0.0.1:3425/v1                              ]
对话请求：http://127.0.0.1:3425/v1/chat/completions
模型目录：http://127.0.0.1:3425/v1/models
API 密钥
[•••••••••••••••]
未检测到环境变量。请填写 API 密钥，或设置环境变量 OPENAI_API_KEY。
也可通过环境变量 OPENAI_API_KEY 提供。
[ 高级设置 ]
────────────────────────────────
模型                         获取模型   测试对话
当前模型：workbuddy/deepseek-v4.1-flash
[模型列表]
模型 ID [________________________] [使用]
```

关键行为：

- 切换提供商时带出基础地址、固定协议、默认模型和密钥占位提示；`custom` 允许选择 OpenAI 兼容或 Anthropic Messages。
- `API 地址` 下方实时显示实际对话请求与模型目录地址，用户不用猜 `/v1` 后面还要不要拼路径。
- `获取模型` 用 `llm_models_endpoint(base)` 请求服务端，成功后替换目录并保留手动添加的模型。
- `测试对话` 用 `llm_chat_endpoint(base, style)` 发一条最小请求，显示 HTTP 状态、实际请求地址和响应片段；已能识别 SSE 响应，不会把事件流当 JSON 报错。
- 内置提供商密钥留空时优先读环境变量；`ollama` / `lmstudio` / 勾选“不需要密钥”的自定义接口可以直接保存。
- 高级设置折叠，只有降级模型和重试策略；默认不占版面。
- 设置窗回到 760×760，单页默认折叠高级设置时模型列表与“模型 ID”都在首屏内。

旧节点 `LLMProviderTabs`、`ThirdPartyProviderPage`、`CustomProviderPage`、`LLMEndpoint`、`LLMModel`、`LLMKey`、`LLMAddModel` 已移除；G172 新节点名见 `docs/178` 的验收脚本。

## 3. 提供商目录

`engine/modules/agent/llm/llm_providers.{h,cpp}` 提供 12 个内置条目：

| id | 提供商 | 协议 | 默认模型 | 密钥环境变量 |
|---|---|---|---|---|
| `openai` | OpenAI | OpenAI | `gpt-4o-mini` | `OPENAI_API_KEY` |
| `anthropic` | Anthropic | Anthropic Messages | `claude-sonnet-4-5` | `ANTHROPIC_API_KEY` |
| `gemini` | Google Gemini | OpenAI 兼容层 | `gemini-2.5-flash` | `GEMINI_API_KEY` |
| `deepseek` | DeepSeek | OpenAI | `deepseek-chat` | `DEEPSEEK_API_KEY` |
| `kimi` | Kimi（Moonshot） | OpenAI | `moonshot-v1-8k` | `MOONSHOT_API_KEY` |
| `openrouter` | OpenRouter | OpenAI | `openai/gpt-4o-mini` | `OPENROUTER_API_KEY` |
| `siliconflow` | SiliconFlow | OpenAI | `Qwen/Qwen2.5-7B-Instruct` | `SILICONFLOW_API_KEY` |
| `groq` | Groq | OpenAI | `llama-3.3-70b-versatile` | `GROQ_API_KEY` |
| `mistral` | Mistral | OpenAI | `mistral-small-latest` | `MISTRAL_API_KEY` |
| `xai` | xAI | OpenAI | `grok-2-latest` | `XAI_API_KEY` |
| `ollama` | Ollama（本机） | OpenAI | `llama3.2` | 不需要 |
| `lmstudio` | LM Studio（本机） | OpenAI | `local-model` | 不需要 |

## 4. 协议与请求

`LlmConfig` 的 `provider`、`api_style`、`api_key_env`、`retry_policy`、`api_key_required` 保持不变：

- `is_configured()` 对本地无密钥提供商放行；
- `api_key_required=false` 时 `api_key` 可为空；
- `api_key` 为空且 `api_key_env` 非空时，`LlmAgent::configure()` 从环境变量读入内存，不落盘；
- `_start_request()` 对 Anthropic 发 `x-api-key` 与 `anthropic-version: 2023-06-01`，OpenAI 兼容仍发 `Authorization: Bearer`。

Anthropic Messages 请求转换与 SSE 解析仍由 `build_chat_request()` / `LlmStream` 负责：system 合并、content blocks、图片 data URI、`tool_use` / `tool_result` 转换和 `message_start/delta/stop` 解析都不变。

重试策略：

| 值 | 行为 |
|---|---|
| `default` | 只重试网络错误、408、429、5xx |
| `always` | 首包前任何失败都重试 |
| `never` | 不重试 |

重试仍只发生在“还没收到正文、没有已提交工具调用”之前；已经开始的流不会重放。

## 5. 验收

| 项 | 结果 |
|---|---|
| 引擎构建（`module_agenthost_enabled=no module_agent_enabled=yes`） | `BUILD_EXIT=0` |
| `tests/g171_provider_settings.py`（G172 夹具） | 87 项 PASS / 0 FAIL |
| 端点规范化 | 设置 `http://127.0.0.1:3425/v1` 后，`describe().endpoint` 为 `.../v1/chat/completions`；`llm_chat_endpoint` / `llm_models_endpoint` 单元断言通过 |
| Magpie 真实对话 | 基础地址 `http://127.0.0.1:3425/v1`、模型 `workbuddy/deepseek-v4.1-flash`：HTTP 200，`assistant_text="pong"`，`prompt_tokens=5362`、`completion_tokens=4`、`finish_reason=stop` |
| Anthropic mock 回路 | 请求头 `x-api-key` / `anthropic-version`、请求体 `model` / `messages`、SSE 文本回包均核对通过 |
| 模型目录拉取 | Anthropic `/v1/models` 与 OpenAI 兼容 `/models` 两个 mock 均核对路径、鉴权头与返回模型 ID |
| G126 计划修复/预算 | PASS |
| G128 视觉设置 | PASS |
| G131 图片预算设置 | PASS |
| G166 Workbench 布局 | headless 30 项，PASS |
| G168 对话上下文 | headful 22 项，PASS |

证据：

- `docs/evidence/g172/settings-model-single-page.png`：单页模型配置、地址解析提示、模型目录、测试对话结果；
- `docs/evidence/g172/provider-settings.log`：G172 全量测试输出；
- `docs/evidence/g172/live-magpie.log`：本机 Magpie 真实对话的 `describe` / 状态 / 历史；
- `docs/evidence/g171/workbench-chat-tab.png` 等：G166 回归截图。

## 6. 已知边界

- **Amazon Bedrock 未实现**：需要 SigV4 和 AWS event stream，和当前 SSE 架构不同；目录里没有假条目。
- **Gemini 走 OpenAI 兼容层**，不是原生 `generateContent` 协议。
- **模型拉取依赖服务端支持 `/models`**：不支持该接口的提供商（或代理只开放聊天接口）会返回 HTTP 错误，界面保留内置清单，仍可手动添加模型 ID。
- **Anthropic 只用 mock 验证过**：没有真实 Anthropic key，真实账户的限流、拒答和长上下文未跑。
- **Magpie 的 `auto/hy4flash-free` 可能只返回 `reasoning_content`**：作为默认模型时正文可能为空；已用 `workbuddy/deepseek-v4.1-flash` 验收真实正文。
- 设置窗是独立子窗口，截编辑器主窗时不会包含它，需单独截窗口。
