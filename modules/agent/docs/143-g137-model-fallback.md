# G137：模型故障降级（同 endpoint 备用模型）

## 问题

G5 的流式失败重试只重试一次，而且用的还是同一个 `model`。当主模型名不存在、网关侧模型下线或单模型 503 时，重试必然再次失败；用户只能手动改设置再重发。外部网关（例如一个 Base URL 下挂多个模型）最适合先用一个备用模型兜底。

## 改动

### 配置

`LlmConfig` 新增 `fallback_model`：

- `llm_configure` 接受 `fallback_model`，空串表示关闭降级；
- `llm_describe()` 回传该字段；
- `llm_state()` 回传 `request_model`（本次实际请求的模型）和 `fallback_used`。

### 请求与重试

- `ask()` 重置 `request_model` / `fallback_used`，然后发主模型。
- `_start_request()` 在构造请求体时复制 config，如果 `request_model` 非空就覆盖 `model`；endpoint、key、工具、图片预算都不变。
- `poll()` 的既有“无文本、无工具调用时重试一次”分支增加降级判断：
  - `fallback_model` 非空且不等于主模型；
  - 当前仍是主模型；
  - 则把 `request_model` 切到备用模型，`fallback_used=true`，`status="retrying_fallback"`，再发一次。
- 备用模型再失败时 `retry_count=1`，不再重试，进入 `failed`。
- 已经收到文本或工具调用的失败不降级，避免把半截回答拼到另一个模型上。
- 降级成功后，同一轮后续工具结果请求继续用备用模型；下一次 `ask()` 重新从主模型开始。

### Workbench / 持久化

- 设置弹窗新增 `LLMFallbackModel`（LineEdit），放在 Model 下方，留空关闭。
- 保存时写入 `llm_configure(options.fallback_model)` 和 `EditorSettings` 的 `agent/llm/fallback_model`。
- `AgentHost::_load_llm_settings()` 启动恢复该键。
- 设置弹窗高度从 640 调到 680。

## 验证

### 后端降级（G7 扩测）

mock LLM 对 `model == "g7-primary-fail"` 返回 HTTP 503，其余模型正常 SSE：

1. 配置 `model=g7-primary-fail`、`fallback_model=g7-mock`；
2. `ask` 后主模型 503，自动切备用；
3. 请求体 `model` 序列必须严格为 `["g7-primary-fail", "g7-mock"]`；
4. `phase=done`、`assistant_text` 含 `G7_UI_OK`、`fallback_used=true`、`request_model=g7-mock`。

结果：

```text
G137_MODEL_FALLBACK=PASS
G7_EXTERNAL=PASS
G7_RESULT=PASS
```

### Workbench 设置（G131 扩测）

G131 fixture 在设置弹窗里断言 `LLMFallbackModel` 存在、初始值 `g131-fallback`；改成 `g131-fallback-2` 保存后，`llm_describe().fallback_model`、`EditorSettings` 和重新打开后的控件值一致。

`G131_RESULT=PASS`（含 `fallback_control/initial/saved/persisted/reopened` 五个新 marker）。

回归：G5 LLM mock、G6 Workbench 均 PASS。

构建：`EXIT=0`，45.33s（`g137-build-1.log`，`INFO: Time elapsed: 00:00:37.65`）。

`tools/check.py`：117 tools / 12 capabilities / 142 Python files，OK。

## 边界

- 只支持同一 endpoint 下的备用模型名，没有 `fallback_endpoint` / 独立 key；跨网关请用反向代理。
- 只降级一次，不支持多级 fallback 链或按错误类型选择模型。
- 不做主动健康检查；只有请求失败且没有产生文本/工具调用时才切换。
- 备用模型的能力位仍按 `config.model` 计算（`capabilities()` 只看 `config.model`），这是已知限制：如果主/备模型视觉或工具能力不同，建议把 `capabilities` override 设成两者交集。
- 不改变 G136：`tools=false` 时主/备模型都不会收到工具 schema。
- Workbench 只显示/编辑备用模型名，不显示“本次是否降级”状态；外部 UI 可读 `ui_state.llm.fallback_used`。
