# G99 引擎内 LLM 视觉输入

> 状态：**完成**。2026-12-03 真窗口编辑器 + mock 端点三阶段验收（自动 `include_image`、`never`、多图预算）30/0；真实模型第 7 任务 33/0，模型从截图回答 `Red`。

## 1. 目标与边界

G5/G98 的 LLM 循环此前只发文本：`vision_mode` 配置存在，但 `build_chat_request()` 没有图片内容块，`tool_result_text()` 还会把 `base64` 剥掉。G99 补的是**最小视觉闭环**：

- 截图工具按需返回 PNG base64；
- 引擎从工具结果提取图片，作为**本次请求的临时 user 消息**发送；
- 图片不写入 `messages`/ChatStore，不污染历史与上下文裁剪；
- 用 `llm_state.images_sent` 等字段让测试独立核对，而不是相信模型说“我看到了”。

不支持：视频、音频、PDF、多图对话持久化、图片编辑回传。

## 2. 截图契约

`editor.view` 的 `action=screenshot` 新增：

| 参数 | 类型 | 默认 | 说明 |
|---|---|---|---|
| `include_image` | bool | `false` | true 时在 `data` 里增加 `mime="image/png"`、`encoding="base64"`、`base64` |

默认 false 保持旧行为：NDJSON 不因一次普通截图膨胀。`dry_run` 只多回 `would_include_image=true`，不编码图片。

`include_image=true` 的 `data` 仍保留 `path/absolute_path/width/height/bytes/camera_restored`；模型可引用路径，但视觉请求只使用 `base64`。

## 3. LLM 侧实现

### 3.1 工具结果提取

`engine/modules/agent/llm/llm_protocol.cpp` 的 `extract_tool_image()` 识别：

- `data.base64` + `data.mime` / `data.path` 扩展名 / `data.format`；
- `data.preview.base64` + `data.preview_mime`（材质离屏预览）；
- `data:` 前缀的 data URL 会被去掉前缀；
- 只接受可判定为 `image/*` 的 MIME；没有 MIME 且路径不是图片扩展名时不发；
- 单张 base64 超过 12 MiB 字符时丢弃，计入 `images_dropped`。

`tool_result_text()` 仍然从 tool 文本里移除 `base64`（含 `data.preview.base64`），只留下 `image_base64_removed` 与 `image_note`。图片本身走下一条 user 消息，避免截图把上下文窗口吃满。

### 3.2 请求级图片消息

模型不需要知道 `include_image` 这个传输层开关：`LlmAgent::_call_tool()` 在 `_vision_enabled()` 为真、工具是 `editor.view`、`action=screenshot` 且模型没有显式给 `include_image` 时自动补 `true`；模型显式传 `false` 仍尊重。直接调用工具的默认值仍是 `false`。

`LlmAgent::_start_request()` 先执行 `_build_request_messages()`（ContextBuilder 裁剪、token 预算都在这里），再追加：

```json
{
  "role": "user",
  "content": [
    {"type": "text", "text": "Visual evidence returned by tools..."},
    {"type": "image_url", "image_url": {"url": "data:image/png;base64,..."}}
  ]
}
```

因此：

- `messages` 里没有大 base64，ChatStore 不会清洗/持久化图片；
- ContextBuilder 不会把图片算进 token 预算，也不会因裁剪丢掉它与 tool 结果的对应关系；
- 每次 `_execute_tool_calls()` 开始前清空上一轮 `pending_images`，避免重复发送；
- 图片在工具结果入队时就裁剪到最近 `max_images_per_step` 张：队列满时先丢最旧一张并计 `images_dropped`，再放入新图；`_start_request()` 只发送当前队列，请求重试不会重复计数。

`vision_mode`：

| 值 | 行为 |
|---|---|
| `never` | 不提取、不发送；tool 文本仍剥掉 base64 |
| `auto` / `always` | 有图片就发；当前两者行为一致，`auto` 留给后续按模型能力自动判定 |

`max_images_per_step` 为 0 时等同关闭。未知值在 `configure()` 里回落为 `auto`。

### 3.3 可核对状态

`llm_state()` 新增：

| 字段 | 含义 |
|---|---|
| `images_sent` | 本次 `llm_ask` 累计发送的图片数 |
| `images_sent_last` | 最近一次 HTTP 请求携带的图片数 |
| `images_dropped` | 超限/超大被丢掉的图片数 |
| `images_pending` | 尚未随请求发出的图片数 |
| `vision_enabled` | 当前配置是否允许发图 |

`llm_reset()`/新一次 `llm_ask` 清零计数；最终回答后 `images_pending=0`，但 `images_sent` 保留供验收。

## 4. 验收

### G99 三阶段确定性验收

`tests/g99_llm_vision.py` + `tests/fixtures/g99-project/`。三个阶段都跑在真窗口编辑器里，探针独立读 `llm_state` 和磁盘文件，不采信模型自述。

1. **multi**：mock 一次返回两个 `editor_view` 截图调用，且故意不传 `include_image`；引擎必须自动补齐，下一请求带 2 张 `data:image/png;base64,` 图片。探针断言 `images_sent=2`、`images_sent_last=2`、`images_dropped=0`、两个 `user://agent/shots/g99-multi-*.png` 存在、正文含 `vision_ok_multi`。
2. **never**：配置 `vision_mode=never`，mock 仍让模型调用截图；探针断言 `vision_enabled=false`、`images_sent=0`、`images_sent_last=0`、`images_pending=0`、截图文件仍生成、正文含 `vision_ok_never`。
3. **budget**：配置 `max_images_per_step=1`，mock 返回两个截图调用；探针断言只发送 1 张、`images_sent_last=1`、`images_dropped=1`、两个截图文件存在、正文含 `vision_ok_budget`。

mock 端另断言至少看到过 2 张图、三个 phase 都出现、所有 data URL 都是合格 PNG、至少 6 次请求。探针共 30 个 `G99_PASS` 断言。

实测（2026-12-03，新二进制）：`G99_REQUESTS=6 MAX_IMAGES=2 PHASES=budget,multi,never PNG_DATA_URL=yes`，`G99_RESULT=PASS`，30 项 PASS / 0 FAIL（日志 `%TEMP%\g99-vision-p93yuj0_\g99.log`）。

### G48 截图回归

`tests/g48_editor_screenshot.py`：

- headless：12/0（日志 `%TEMP%\g48-headless-new.log`）；
- `--headful`：22/0，新增默认截图不含 `base64`、`include_image` 返回 `image/png`、PNG base64 以 `iVBOR` 开头（日志 `%TEMP%\g48-headful-new.log`）。

### G5 文本循环回归

`tests/g5_llm.py`：`G5_RESULT=PASS`，10 个 mock 任务 + 瞬时重试均未受视觉改动影响（日志 `%TEMP%\g5-new.log`）。

### 真实模型第 7 任务

`tests/real_model_e2e.py --headful --vision` 在 G98 六任务后追加 `vision_box`：

- 探针选中并聚焦 `Box`（材质已改为红色）；
- 模型只需调用 `editor_view` 截图；提示词不再要求 `include_image=true`，由 LLM 循环在视觉开启时自动补齐；
- 探针检查 `images_sent>=1`、`images_dropped=0`、截图文件存在、回答含 `red`；
- 实测 `auto/deepseek-v4.1-flash` 回答 `Red`，`vision_image_sent` 等 6 项全 PASS，总计 33 项 / 0 失败（日志 `%TEMP%\real-model-e2e-5g4mnqw7\real-model.log`）。

## 5. 已知边界

- 截图必须在有窗口的编辑器进程里；headless 仍回 `precondition_failed(no_render_output)`，所以 `--vision` 强制要求 `--headful`。
- 图片只随请求存活，不写入 ChatStore；重启/切换会话后模型不会再看到旧图。
- 单张 base64 上限 12 MiB 字符；超出直接丢弃并计 `images_dropped`，不会截断成坏 data URL。
- 只发送工具结果里的图片；用户直接上传图片、视频/音频帧、PDF 尚未接入。
- `vision_mode=never` 下截图仍可生成文件，但不会提取/发送图片；`images_sent` 保持 0。
- 当前 `auto` 与 `always` 等价；没有按模型能力自动探测。
- 截图包含编辑器网格/gizmo/选中框，是“用户当前看到什么”的证据，不是离屏干净渲染。
