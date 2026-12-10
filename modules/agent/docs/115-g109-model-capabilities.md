# G109：模型能力表

## 目标

G106/G107 已经让外部 UI 能读到 `vision_enabled` 和轻量指标，但“这个模型会不会用工具、能不能看图、上下文多大”仍只能由配置或调用方推断。G109 在 `LlmAgent` 上补一个模型能力表，先解决三件事：

- `ui_state.llm.capabilities` 明确给出 `tools`、`vision`、`context_window`；
- `agent/stats.llm.capabilities` 能在轻量面板里看到同一份值；
- `vision_mode=auto` 遇到已知不支持视觉的模型时不再发送图片块。

这不是模型网关或计费系统：能力表是**声明**，不改变工具面，也不自动改 `context_tokens` 预算。

## 契约

`LlmAgent::capabilities()` 返回：

```json
{
  "tools": true,
  "vision": true,
  "context_window": 128000,
  "source": "builtin",
  "matched": "gpt-4o"
}
```

| 字段 | 含义 |
| --- | --- |
| `tools` | 模型是否声明支持工具调用；当前不据此裁剪 `tools/list` |
| `vision` | 模型是否声明支持图片输入 |
| `context_window` | 模型上下文窗口的提示值；`0` 表示未知。它不自动改写 `context_tokens` |
| `source` | `builtin`（内置模式命中）、`override`（配置覆盖）、`assumed`（未知模型兜底） |
| `matched` | 命中的模式子串；`override` 时为 `configure`；`assumed` 时为空 |

内置模式按模型 id 的小写子串匹配，顺序从具体到宽泛。当前覆盖：

| 模式 | tools | vision | context_window |
| --- | --- | --- | --- |
| `gpt-4o` | true | true | 128000 |
| `gpt-4.1` | true | true | 1047576 |
| `gpt-4-vision` / `gpt-4-turbo` | true | true | 128000 |
| `gpt-4` | true | false | 8192 |
| `gpt-3.5` | true | false | 16385 |
| `claude` | true | true | 200000 |
| `gemini` | true | true | 1048576 |
| `qwen2.5-vl` / `qwen3-vl` / `qwen2-vl` / `qwen-vl` | true | true | 131072 |
| `qwen` | true | false | 131072 |
| `deepseek` | true | false | 131072 |
| `glm-4v` | true | true | 131072 |
| `glm` | true | false | 131072 |
| `llava` / `internvl` / `minicpm-v` | true | true | 32768 |
| 含 `vision` 的模型名 | true | true | 131072 |
| `doubao` | true | false | 131072 |

未知模型返回 `source=assumed`、`tools=true`、`vision=true`、`context_window=0`，保持 G109 之前的行为，避免自定义网关因为名字不认识而突然看不到截图。

`llm_configure` / `agent/ui_command` 的 `configure` 可以传 `capabilities` 对象覆盖：

```json
{
  "model": "my-gateway-model",
  "capabilities": {
    "tools": true,
    "vision": false,
    "context_window": 64000
  }
}
```

- 只接受 `tools`/`vision` 的布尔值和 `context_window` 的数值；其他类型忽略；
- `context_window` 收敛到 `[256, 2000000]`；
- 传入空对象 `{}` 清空覆盖，回到内置/兜底结果；
- 不传 `capabilities` 时保留上一次覆盖，避免普通 configure 把能力声明冲掉。

`vision_mode` 与能力表的关系：

| `vision_mode` | 行为 |
| --- | --- |
| `never` | 强制不发图片，优先于能力表 |
| `always` | 强制发图片，优先于能力表；用于已知网关能看图但名字未收录的情况 |
| `auto` | 未知模型（`assumed`）按旧行为发图；已知 `vision=false` 的模型不发行图片块；已知 `vision=true` 正常发 |

因此 `capabilities.vision` 是模型声明，`state.vision_enabled` 是本次请求的实际开关，两者可能因 `always`/`never` 不同。

## 实现

- `engine/modules/agent/llm/llm_agent.h`：新增 `Dictionary capabilities() const;` 与 `Dictionary capability_override;`。
- `engine/modules/agent/llm/llm_agent.cpp`：
  - `configure()` 解析 `options.capabilities`，做类型检查和范围收敛；
  - 新增内置模式表与 `LlmAgent::capabilities()`；
  - `describe()` 增加 `capabilities`，因此 `state()`、`ui_state.llm`、`llm_configure` 的返回都自动带出；
  - `_vision_enabled()` 在 `auto` 下读取能力表，`always`/`never` 保持显式优先。
- `engine/modules/agent/external/external_server.cpp`：`agent/stats` 的 LLM 白名单增加 `capabilities`。
- 工具面仍是 **117 tools / 12 capabilities**；G109 没有新增工具，也没有改 `tools.list`。

## 验证

构建：`module_agent` 增量编译 + editor 链接通过。

`tests/g7_external.py` 在 G107 stats 断言之后新增：

- 当前 mock 模型（`g7-mock`）返回 `source=assumed`、`tools=true`、`vision=true`、`context_window=0`；
- `gpt-4o` 命中 `builtin/gpt-4o`，`vision_enabled=true`；
- `deepseek-v4.1-flash` 命中 `builtin` 且 `vision=false`，`auto` 下 `vision_enabled=false`；
- 同一模型 `vision_mode=always` 时 `vision_enabled=true`，证明显式强制仍优先；
- `capabilities={tools:false,vision:false,context_window:64000}` 返回 `source=override`，并关闭 auto 视觉；
- `capabilities={}` 清空覆盖，回到 `builtin`；
- `agent/stats.llm.capabilities` 存在。

真实运行结果：

```text
G7_EXTERNAL=PASS
G7_RESULT=PASS
```

回归：

```text
tools/check.py: 117 tools / 12 capabilities, 128 Python files, checks OK
G6: G6_RESULT=PASS
G73: G73_RESULT=PASS（phase one + phase two）
G75: G75_RESULT=PASS
G99: G99_RESULT=PASS（budget / multi / never，PNG_DATA_URL=yes）
```

证据：

- `docs/evidence/g109/build.log`
- `docs/evidence/g109/check.txt`
- `docs/evidence/g109/g7-external.log`
- `docs/evidence/g109/g6-workbench.log`
- `docs/evidence/g109/g73-chat.log`
- `docs/evidence/g109/g75-cards.log`
- `docs/evidence/g109/g99-vision.log`

## 边界

- 能力表是提示，不是模型探测；没有发起“模型是否真的支持工具/图片”的网络探测。
- `tools=false` 目前只影响 UI 展示，不裁剪 `tools.list` 或禁用工具循环；真正的降级策略仍待后续里程碑。
- `context_window` 不自动修改 `context_tokens`；上下文预算仍由 `configure.context_tokens` 控制。
- 成本估算、逐轮 trace、多客户端配额不在 G109 范围内。
- 内置模式是保守列表，不追求覆盖所有模型；未收录模型用 `capabilities` 覆盖，或显式 `vision_mode=always`。
- 原生 Workbench 的只读展示由 G110 接到设置对话框，见 `docs/116`。
