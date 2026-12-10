# G236 游戏开发 Agent 前后端缺口关闭（第一批 + 附件扩展）

> 状态：第一批与附件扩展已实现并完成无头/真机回归，**已用本机网关跑通真实模型图片输入**；PDF/音频/视频真实模型探针已跑，发送链路 3/3、模型理解 0/3（网关/模型不支持）。附件可用性校验已编译、已检查，未做真机拖拽回归。`playtest.run` 已编译、真游戏进程验收 30/30，并完成真实模型任务层验收 22/22：模型自建 `task.plan`、自生成 `playtest.run` 步骤、用 `task.verify` 收口。
> 工具面：审计时 124 个工具 / 12 个能力位；新增 `playtest.run`（T3、`editor_only`、dry-run）。当前为 128 个，后续增量见 [251](251-capture-stats-and-ledger.md)。
> 证据目录：[docs/evidence/g236](evidence/g236)。

## 1. 本轮关闭的七项

| # | 缺口 | 层 | 入口 | 验收 |
|---|---|---|---|---|
| 1 | 用户只能发文字，图片拖进来只会当附件 | 前端 + 后端 | `agent/ui_command ask.images`、`AgentHost::llm_ask`、`LlmAgent::ask` | 模型收到 `image_url` 内容块；`images_sent=1` |
| 2 | 发错消息只能重开对话 | 前端 + 后端 | `agent/ui_command fork`、`LlmAgent::fork`、用户气泡“编辑并重发” | 分叉后历史只剩新用户轮；旧轮不再发给模型 |
| 3 | 计划里一步失败只能逐个重试 | 前端 + 后端 | `agent/ui_command retry_plan`、`LlmAgent::retry_failed_tools`、错误卡“重试失败步骤” | 只重跑失败调用；成功结果原位保留，消息数不膨胀 |
| 4 | 截图只能看，不能读某个像素 | 后端 | `runtime.capture sample_x/sample_y` | 真游戏进程返回像素坐标、`#rrggbbaa`、RGBA |
| 5 | `scene.batch` 只能写资源句柄，跨场景换贴图要手动回读句柄 | 后端 | `scene.batch` 的 `value` 支持 `res://` 路径 | 两个场景同批换纹理并保存 |
| 6 | 导出失败只说“不可导出”，不区分缺模板 | 后端 | `export.run` 的 `template_status` | 返回 `missing/ready/unavailable` 与安装提示 |
| 7 | 父代理每轮都拿全量工具 schema，计划外的写面也能看到 | 后端 | `LlmAgent::_build_tools` 按任务计划裁剪 | 计划声明 `scene.mutate` 后，工具 schema 从 123 降到 48 |

## 2. 用户附件输入（图片 / PDF / 音频 / 视频）

**链路**：Workbench 附件 chip → `AgentDock::_composer_attachment_files()` → `AgentHost::llm_ask(prompt, session, attachments)` → `LlmAgent::ask` → 请求里的 `text + 对应内容块` user 消息。

- 支持两种入参：字符串路径，或 `{path, base64, mime, kind/type, format, filename, width, height}`。
- 路径接受 `res://`、`user://` 与绝对路径；无协议前缀的相对路径按 `res://` 处理。
- 图片：`png/jpg/jpeg/webp`，单次最多 8 张；原始文件 8 MiB；base64 12 MiB。
- PDF：`pdf`，`type:"file"` + `file_data:"data:application/pdf;base64,..."`；原始 16 MiB；base64 24 MiB。
- 音频：`wav/mp3`，`type:"input_audio"` + `{data, format}`；原始 16 MiB；base64 24 MiB。
- 视频：`mp4/m4v/webm/mov`，`type:"video_url"` + `data:<mime>;base64,...`；原始 16 MiB；base64 24 MiB。
- 用户附件只在本次请求的首轮发一次，不写入 ChatStore；工具截图仍按原来的每步图片预算注入。
- 图片受视觉开关与图片预算限制；PDF/音频/视频不受 `vision_mode` 影响，按网关是否支持对应内容块决定成败。
- Workbench 会从 `files`、`os_files`、`resource` 三类拖拽数据里收集受支持文件，按路径去重后随消息发送，发送后清空当前附件。
- **不支持的文件不再静默丢弃**：拖入 `.txt`、`.zip`、`.m4a` 等格式时，附件 chip 仍会显示，但副标题变成琥珀色提示“不支持 N 个文件；仅支持图片、PDF、WAV/MP3、MP4/WEBM/MOV”；如果输入框为空、只剩这些不支持的文件，发送会被拦下并提示原因，而不是把路径当文本发给模型。混合拖拽时，受支持文件照常发送，状态栏会说明忽略了几个。

**验证**：确定性 SSE 服务端分别检测到 `image_url`、`file`（PDF）、`input_audio`（wav）、`video_url`（mp4）；一次三附件请求 `attachments_sent=3`、`images_sent=0`。

**真实模型**：本机网关 `127.0.0.1:3425/v1` 开启时，`auto/deepseek-v4.1-flash` 收到一张 64×64 红色 PNG，回答简体中文“红色”，`images_sent=1`、`tool_call_count=0`，历史不保存图片载荷。真实模型对 PDF/音频/视频的解析能力取决于网关和模型，本轮未把它写成“已验证”。

**真实模型 PDF / 音频 / 视频探针（2026-12-08）**：`tests/g236_real_media.py` 用与 Workbench 相同的 `agent/ui_command ask` 路径，分别发送 `secret.pdf`（文本 `The secret word is BANANA.`）、`secret.wav`（朗读同一句话）和 `secret.mp4`（前半红、后半蓝）。结果：

- 三个附件都到达引擎发送层，`attachments_sent_last=1`，发送链路 3/3。
- PDF：网关返回 `HTTP 400 ... unsupported content type at index 1: file`，没有进入模型。
- 音频：网关返回 `HTTP 400 ... unsupported content type at index 1: input_audio`，没有进入模型。
- 视频：网关返回 `HTTP 400 ... does not support video input: no model of the routing group DeepSeek V4.1 Flash takes video`。
- 结论：当前本机网关/模型对三种媒体的**理解能力 0/3**；这是网关/模型能力边界，不是引擎发送链路失败。不能把“内容块已发出”写成“模型已支持”。
- 补充：绕过引擎、直连同一网关的非流式探测中，PDF/音频返回 200，但模型明确回答“无法读取 PDF / 无法听到音频”；视频仍返回 400。流式与非流式路由的拒绝方式不同，结论一致。

因此 Workbench 仍接受这三类附件，是因为换成支持对应内容块的网关/模型后无需改前端；当前模型下会收到明确错误，而不是静默丢失。

**边界**：音频只接 `wav/mp3`；视频使用 OpenAI 兼容网关常见的 `video_url` 扩展，不是所有提供商都接受；PDF 使用 Chat Completions 的 `file` 内容块，模型不支持时网关会返回错误，而不是静默当文本。

## 3. 消息分叉 / 编辑重发

`LlmAgent::fork(index, prompt, session, images)`：

1. 校验 `index` 指向 user 消息；
2. 截断到该消息之前，保留 system；
3. 持久化截断后的历史；
4. 用新文本（可带图片）重新走 `ask`；
5. 启动失败时恢复原 messages 并重新持久化，避免“点了编辑，历史却没了”。

入口有三个：用户气泡下的 `CardEditMessage`（弹窗 `EditMessageDialog` / `EditMessageInput`）、`AgentHost::llm_fork`、外部桥 `agent/ui_command {action:"fork"}`。

**验证**：第一轮发图后，从 `message_index=1` 分叉为 `g236-fork-edited`；模型侧统计到的用户轮为 1，图片未重复发送。

**边界**：只允许从 user 消息分叉；从 assistant/tool 消息点编辑会被拒绝。分叉是“截断并新建后续”，不是复制出平行会话。

## 4. 计划步骤批量重试

`LlmAgent::retry_failed_tools()` 找到最近一条带 `tool_calls` 的 assistant 消息，扫描其后的 tool 结果：

- 跳过 `ok=true`、`rejected_by_user`、`cancelled`；
- 其余失败调用重新执行；
- 用 `retry_result_slots` 把新结果**原位替换**旧 tool 消息，而不是追加；
- 完成后走正常的 `_finish_tool_round()`，让模型基于更新后的结果继续。

**验证**：一轮两个调用（一个成功、一个 `not_found`），`retry_plan` 返回 `retried=1`；模型两次看到的消息数都是 2，没有出现第 3 条 tool 消息。

**修复的隐蔽问题**：`pending_tool_calls = failed_calls` 共享同一个 `Array`，执行过程会清空它；如果先执行再读 `failed_calls.size()`，`retried` 会恒为 0。现在在执行前保存 `retry_total`。

## 5. `runtime.capture` 像素采样

新增两个 float 参数 `sample_x`、`sample_y`，默认 `-1.0` 表示不采样：

- 必须同时提供；只给一个返回 `invalid_params`；
- 范围 `0..1`；
- 在 `max_width` 缩放后的图像上采样，`pixel_x = int(x * (width - 1))`；
- 返回 `sample {x,y,pixel_x,pixel_y}`、`color`（`#rrggbbaa`）、`rgba[4]`。

调用链是 `tool_runtime_capture` → `RuntimeManager::capture` → 游戏进程 `RuntimeServer::_capture`。采样参数必须由 `RuntimeManager` 显式转发，否则只会停在编辑器侧。

**验证**：真游戏进程、`max_width=64` 得到 64×36，`sample=(0.5,0.5)` 对应像素 `(31,17)`，颜色为 9 位 `#rrggbbaa` 且 alpha > 0；单轴与 `1.5` 越界分别被拒绝。

**边界**：无头模式没有渲染器，仍返回 `unsupported/no_renderer`；采样只读，不改变截图文件。

## 6. `scene.batch` 跨场景资源引用

`scene.batch` 的 OBJECT 属性现在接受：

```json
"texture": "res://art/player.png"
```

或：

```json
"texture": {"path": "res://art/player.png"}
```

仍支持原来的 `{"handle": N}`、整数句柄与 `null`。

校验与加载顺序：

1. 只接受 `res://` / `user://`，拒绝 `..`；
2. `ResourceLoader::load`，失败返回 `not_found`；
3. 按属性的 `PROPERTY_HINT_RESOURCE_TYPE` 做 `is_class()` 校验，类型不匹配返回 `property value does not match ...`；
4. 加载成功才写属性；批量原子失败时不落盘。

该能力在 `resource_value::coerce()` 里实现，因此 `resource.set`、`scene.node.set`、`resource.mutate` 也同时获得“资源路径”写法；这是新增路径，不改变原有句柄语义。

**验证**：`g236_gaps` 用 `.tres` 纹理完成 dry-run、提交、保存后文件含 `ExtResource`；不存在的路径返回 `not_found`；既有 `g96_scene_batch_nodes` 24 项全过。

**边界**：资源必须先能被 `ResourceLoader` 加载（导入后的 PNG 或文本 `.tres`）；直接复制进项目、尚未导入的 PNG 在 headless 下加载不到，这不是路径解析失败。

## 7. 导出模板检测

`export.run` 的 `data` 新增：

- `template_status`：`missing` / `ready` / `unavailable`；
- `template_hint`：仅 `missing` 时出现，提示安装与当前编辑器构建匹配的导出模板。

安装包仍不包含导出模板，缺模板时仍返回 `export_unavailable`；本轮只是把“为什么不可导出”说清楚。

## 8. 任务级工具裁剪

`LlmAgent::_build_tools()` 在生成 schema 后执行：

1. 只对非 ephemeral、且当前 session 有任务计划的父代理生效；
2. 从 `steps[].tool` 提取工具族（第一个点号前的部分）；
3. 保留：计划声明的工具族、所有 `capability` 以 `.read` 结尾的工具、`task.*`、`agent.*`；
4. 计划里没有任何 `tool` 时不过滤。

**验证**：模型先调用 `task.plan` 声明 `scene.mutate`，下一轮请求的工具数从 123 降到 48；`scene.mutate`、`scene.query`、`resource.query`、`workspace.read`、`task.plan`、`agent.spawn` 保留，`resource.mutate`、`animation.mutate` 被隐藏。

**已知取舍**：计划没有声明的写工具会被隐藏。计划必须把要用的工具族写全；否则模型只能读、不能写该族。当前没有“关闭裁剪”的开关，这是有意的默认行为，后续如果发现计划质量不稳定，再加 `plan_tool_pruning` 配置。

## 9. 验证记录

| 命令 | 结果 | 证据 |
|---|---|---|
| `python tools/check.py` | `checks: OK (124 tools, 12 capabilities, 179 Python files)` | [contract-check.txt](evidence/g236/contract-check.txt) |
| `python tests/g236_gaps.py --headless` | `PASS checks=11 failed=0` | [tool-gaps.txt](evidence/g236/tool-gaps.txt) |
| `python tests/g236_llm.py --headless` | `PASS checks=25 failed=0` | [llm-loop.txt](evidence/g236/llm-loop.txt) |
| `python tests/g236_real_image.py --headless --settings-file ...` | `PASS checks=10 failed=0` | [real-image.txt](evidence/g236/real-image.txt) |
| `python tests/g236_real_media.py --headless --settings-file ...` | `REPORT transport=3/3 understanding=0/3 unsupported=3` | [real-media.txt](evidence/g236/real-media.txt) |
| `python tests/g236_playtest.py --headless` | `PASS checks=30 failed=0`（含任务层证据链） | [playtest-run.txt](evidence/g236/playtest-run.txt) |
| `python tests/g236_playtest_model.py --headless --settings-file ...` | `PASS checks=22 failed=0`（真实模型自建计划、自生成步骤、verify 收口） | [playtest-model.txt](evidence/g236/playtest-model.txt) |
| `python tests/g68_tool_layer.py`（真窗口） | `PASS checks=34 failed=0` | [capture-sampling.txt](evidence/g236/capture-sampling.txt) |
| `python tests/g96_scene_batch_nodes.py --headless` | `PASS checks=24 failed=0` | [scene-batch-regression.txt](evidence/g236/scene-batch-regression.txt) |

构建：`D:\godot-master\godot-master`，`platform=windows target=editor accesskit=no d3d12=no module_agenthost_enabled=no module_agent_enabled=yes -j6`；附件改动首次全量 `EXIT=0`（53.24 s），最后一次增量 `EXIT=0`（17.50 s）。附件可用性校验补丁增量构建 `EXIT=0`（50.73 s，最终修正后 17.07 s）。`playtest.run` 首次编译因缺少 `core/os/time.h` 失败，补 include 后增量 `EXIT=0`（23.86 s）；断言归一化修正后增量 `EXIT=0`（18.61 s / 16.75 s）。任务层接入三次增量构建均 `EXIT=0`（20.75 s / 24.77 s / 15.04 s）。

附件可用性校验只改了 Workbench 的 chip 文案与发送前置判断，没有改拖拽协议；`g179_artifact_drop.py` 需要真实编辑器窗口并注入鼠标事件，按用户要求不接管桌面输入，本轮**没有重跑**。因此这条是“已编译、已检查、未做真机拖拽回归”，不是“已真机验证”。构建与无头回归记录见 [attachment-guard-build.txt](evidence/g236/attachment-guard-build.txt)。

`g236_llm` 使用确定性 OpenAI SSE 服务端，不依赖外网、不读取用户密钥；验证的是引擎内 LLM 循环与内容块形状，不是模型质量。真实模型图片验收使用本机已开启的网关，测试进程只在内存里读取 `agent/llm/*` 并 `configure`，不写回 `EditorSettings`，不打印密钥；验证的是“图片能到达模型、模型能用中文回答”，不是对模型视觉精度的评分。

## 10. 改动文件

| 文件 | 内容 |
|---|---|
| `engine/modules/agent/llm/llm_agent.h/.cpp` | 附件内容块、`fork`、`retry_failed_tools`、原位替换、任务级裁剪、`retried` 计数修复 |
| `engine/modules/agent/agent_host.h/.cpp` | `llm_ask` 附件、`llm_fork`、`llm_retry_failed_tools`、附件归一化、`ui_command` 的 `ask/fork/retry_plan`、`message_index` 浮点整数兼容 |
| `engine/modules/agent/ui/agent_dock.h/.cpp` | 附件路径收集/去重、编辑弹窗、失败步骤按钮、不支持附件的 chip 提示与发送拦截 |
| `engine/modules/agent/llm/chat_presentation.cpp` | user 卡片带 `message_index` |
| `engine/modules/agent/runtime/runtime_server.cpp` | 像素采样、默认 `-1` 哨兵 |
| `engine/modules/agent/runtime/runtime_manager.cpp` | 转发 `sample_x/sample_y` |
| `engine/modules/agent/resource/resource_value.cpp` | OBJECT 属性接受资源路径 |
| `engine/modules/agent/scene/scene_batch_tools.cpp` | 批量属性委托 `resource_value::coerce` |
| `engine/modules/agent/project/project_tools.cpp` | `template_status` / `template_hint` |
| `engine/modules/agent/runtime/runtime_tools.h/.cpp` | `playtest.run` 同步编排、步骤断言、停止与报告 |
| `engine/modules/agent/core/team_policy.cpp` | 游戏团队 `orchestrator/designer/level/engineer/qa` 放行 `playtest.run` |
| `engine/modules/agent/llm/llm_agent.cpp` | 系统提示要求可玩行为走 `playtest.run`，而不是桌面键鼠 |
| `specs/tools/task.toml` | `task.plan` 步骤/验收、`task.verify` 证据字段说明 |
| `specs/tools/runtime.toml` | `sample_x/sample_y`、`playtest.run` 及五类步骤字段 |
| `engine/modules/agent/register_tools.cpp` | 生成物，124 工具 |
| `tests/g236_gaps.py` | 工具面验收 11 项 |
| `tests/g236_llm.py` | LLM 回路与附件内容块验收 25 项 |
| `tests/g236_real_image.py` | 真实模型图片验收 10 项（可选，需本机网关） |
| `tests/g236_real_media.py` | 真实模型 PDF/音频/视频探针，拆分发送链路与模型理解（可选，需本机网关） |
| `tests/g236_playtest.py` | `playtest.run` 真游戏进程起停、输入、等待、断言、清理、任务层证据链验收 30 项 |
| `tests/g236_playtest_model.py` | 真实模型自建计划、自生成步骤、`task.verify` 收口验收 22 项 |
| `tests/fixtures/g236-playtest/` | 640×360 可玩切片；金币、终点、`playtest_state/reset` 命令 |
| `tests/fixtures/g236-media/` | `secret.pdf` / `secret.wav` / `secret.mp4` 探针素材 |
| `tests/g68_tool_layer.py` | 补像素采样真机断言 |

## 11. 仍未关闭的边界

- 附件传输层已支持图片、PDF、音频（wav/mp3）、视频（mp4/webm/mov）；当前本机网关/模型只真正理解图片，PDF/音频/视频的模型理解 0/3，失败方式是网关 400 或模型明确拒读，不是引擎静默丢失。要真正支持，需要换支持对应内容块的网关/模型，或先在本地把 PDF/音频转成文本、视频抽帧成图片。
- 独立 Web 前端：**不做**。游戏引擎里的 Agent 前端就是编辑器内的 Workbench；再做一个浏览器壳只会多一套登录、状态同步和打包，不增加引擎能力。
- 标准 MCP transport（stdio/SSE）未做；外部桥仍是本地 NDJSON JSON-RPC。MCP 只是给 Claude Code/Cursor 这类外部客户端用的适配层，不是游戏引擎的核心功能；如果要做，只能是独立可选侧车，不能进引擎热路径。
- 递归子代理深度上限 2，depth 2 只读；预算逐层吸收，不是共享原子池。
- `runtime.script` 只在 debug 游戏进程可用，仅 `res://` `.gd`、单方法、T3、非沙箱，发布包不可用。
- `scene.query` 超过 2000 节点返回 `too_large`。
- `scene.batch` 不能保留脚本实例状态。
- 导出模板不随安装包分发，`export.run` 仍可能因缺模板不可用。
- 任务级裁剪默认开启，计划未声明的写工具会被隐藏。
- 本轮未做 Workbench 按钮的鼠标点击自动化；按用户要求不接管桌面输入。按钮、弹窗、处理器已编译并通过 API 层动作路径验证，视觉与点击仍建议人工过一遍。

## 12. 技术栈边界：为什么仓库里有 Python

产品运行时只有两层：

- **C++ 引擎模块**：`engine/modules/agent/`，工具分发、编辑器 UI、LLM 循环、运行时桥。
- **GDScript**：只用于用户在 Godot 里执行的项目脚本，以及测试夹具里的探针。

Python 不是产品依赖，也不随安装包发布。仓库里的 `tests/*.py` 是**验收脚本**：启动真编辑器、连 TCP/WebSocket、mock OpenAI SSE、断言 JSON-RPC 回包。它做的是“从外部驱动和核对引擎”，用 C++ 重写只会把秒级回归变成分钟级编译，收益为零；只要产品运行时不 import Python、安装包不携带 Python，就不违反技术栈。

标准 MCP 和 Web 前端也是同一个判断：它们不是引擎能力，而是外部适配层/另一个壳。引擎已经有本地 NDJSON JSON-RPC 外部桥（`initialize`、`tools/list`、`tools/call`、`agent/ui_command` 等）；MCP 只是在它前面加 transport，不会让 Agent 多出任何工具。除非明确要接 Claude Code/Cursor，否则不做；要做也只能是可选侧车，不能进 `engine/modules/agent/` 的热路径。

## 13. 配置边界

本轮没有修改模型配置的保存/清理逻辑，没有删除 `EditorSettings` 里的网关地址、模型名或密钥，也没有把本地网关改成对外监听。测试使用临时项目和进程内 mock 端点，现有 `127.0.0.1` 网关配置保持原样；网关仍只有在本机进程启动时才可用。真实模型测试进程只读取现有 `agent/llm/*` 到内存再 `configure`，不写回设置文件、不打印密钥；测试结束后配置文件的修改时间未变化。

## 14. `playtest.run`：游戏进程里的手脚

### 14.1 为什么不是桌面自动化

游戏 Agent 缺的不是“再点一下编辑器”，而是**能进入游戏进程里跑、操作、观察、判断**。桌面鼠标键盘接管会跟用户抢输入，也无法知道游戏内部状态；因此这里做的是引擎侧的游戏运行时编排：

```text
editor tool call
  → playtest.run
    → runtime.run(action=start)          起独立游戏进程
    → runtime.run(action=query) 轮询 ready
    → wait / input / capture / command / step  顺序执行
    → runtime.run(action=query, stop)    收尸并取日志
  → 一份结构化报告
```

一次调用完成“起游戏 → 等就绪 → 按住方向键 → 等 4 秒 → 松开 → 调游戏命令断言 → 停进程 → 返回报告”。Agent 不需要自己维护 run_id，也不需要把五六个工具调用的状态拼起来。

### 14.2 契约

`playtest.run`：能力 `runtime.control`，T3，`editor_only`，支持 `dry_run`，主线程同步执行。

| 参数 | 类型 | 默认 | 说明 |
|---|---|---|---|
| `scene` | string | 空 | `res://` 场景；空则用 `application/run/main_scene` |
| `ready_marker` | string | 空 | 传给 `runtime.run` 的就绪标记 |
| `timeout_ms` | int | 30000 | 起进程与就绪轮询预算，1k–120k |
| `steps` | array | 必填 | 1–128 步 |
| `stop` | bool | true | 场景结束后是否停游戏进程 |

步骤类型：

| `type` | 参数 | 行为 |
|---|---|---|
| `wait` | `mode`、`frames`、`milliseconds`、`timeout_ms` 等 | 转调 `runtime.wait` |
| `input` | `kind`、`action`、`keycode`、`pressed`、`position` 等 | 转调 `runtime.input`；`run_id` 由工具补 |
| `capture` | `save_to`、`viewport`、`max_width`、采样坐标等 | 转调 `runtime.capture` |
| `command` | `command`、`args`、`expect` | 转调 `runtime.command`；`expect` 做确定性断言 |
| `step` | `frames`、`timeout_ms` | 转调 `runtime.step` |

`command` 的 `expect` 与游戏返回的 **`value` 负载**逐键比较，不跟传输信封 `{action,command,run_id,value}` 比。数值比较接受 JSON 的 float 与 GDScript 的 int（例如 `3` 与 `3.0` 相等），避免 `Variant` 严格类型导致假失败。断言失败返回 `assertion_failed`，报告里带 `expected_key`、`expected`、`got` 和完整步骤结果。

### 14.3 报告

成功和失败都返回同一形状：

`run_id`、`scene`、`step_count`、`completed_steps`、`steps[]`、`failed_step`、`status`、`elapsed_ms`、`logs_tail`、`logs_truncated`、`logs_source`、`log_path`、`errors`、`screenshot`；失败时另带 `failure_code`、`failure_message`。

- `status` 来自最后一次 `runtime.run(action=query)`，正常停止为 `stopped`；
- 任一步失败即停止后续步骤，但仍会执行最终 `stop`，不把游戏进程留在后台；
- `dry_run` 只返回 `{would_run, scene, step_count, steps:[{index,type,label}]}`，不启动进程。

### 14.4 验收

夹具 `tests/fixtures/g236-playtest/`：640×360，蓝色方块用 `ui_right/ui_left` 以 180 px/s 移动；三枚金币在 x=200/320/440；中心到 x=560 算到达终点；游戏注册 `playtest_state` 与 `playtest_reset` 两个命令。

`tests/g236_playtest.py --headless` 30/30：

1. `playtest.run` 在危险档工具列表可见；
2. dry-run 只给计划，不启动；
3. 真进程跑“重置 → 按住右 → 等 4 秒 → 松开 → 断言 coins=3/at_goal/done”；
4. 最后一帧 `x≈548`、`coins=3`、`at_goal=true`、`done=true`，报告 `status=stopped`；
5. 用 `runtime.run query` 再查同一 run_id，确认进程已停；
6. 故意断言 `coins=99`，返回 `assertion_failed`、`failed_step=0`、`expected_key=coins`，且失败路径同样停进程；
7. 计划步骤命名 `playtest.run`，成功调用写入步骤 evidence，`task.verify` 用该 `call_id` 收口到 done（详见 14.6）。

实测总耗时约 4.7 秒/场景（含起停进程），报告带日志尾。证据见 [playtest-run.txt](evidence/g236/playtest-run.txt)。

### 14.5 边界

- 同步编排，受 `timeout_ms` 与工具调用超时限制；不是长期后台任务队列。
- 只操作**游戏进程**，不接管桌面、不向用户的编辑器窗口注入鼠标键盘。
- `capture` 在 headless 下仍返回 `unsupported/no_renderer`；需要看图时用真窗口或后续的离屏渲染路径，本切片不把截图当断言依据。
- 步骤最多 128 个，避免一次调用里塞进不可审计的长流程；长流程应拆成多次 `playtest.run` 或由外层任务系统编排。
- `command` 断言只读游戏主动注册的命令；没有注册命令的游戏只能做输入/截图/状态观察，不能凭空读内部变量。

### 14.6 接到任务层：模型自己生成可玩验收

`playtest.run` 只有被模型主动选进计划、跑成功、并作为证据收口，才算“Agent 的手脚”。这条链路已经接通：

```text
task.plan(steps:[{tool:"playtest.run", intent:"运行可玩切片"}], acceptance:["金币收齐并到达终点"])
  → playtest.run(模型生成的 wait/input/command 步骤)
  → TaskStore::record_tool_result 把成功 call_id 写进该步骤 evidence
  → task.verify(results:[{index:0, passed:true, evidence_call_ids:[call_id]}])
  → task 状态 done，acceptance_passed=1
```

关键约束：

| 位置 | 行为 |
|---|---|
| `task.plan` | 步骤 `tool` 必须写精确工具名 `playtest.run`；计划一旦命名工具，`_build_tools` 会保留该工具 family，模型仍能在后续回合看到它 |
| `TaskStore::record_tool_result` | 只记录计划建立后、在本任务会话内成功执行的调用；`confirmation_required` 不算步骤尝试 |
| `task.verify` | `results[].index` 是 acceptance 下标；`evidence_call_ids` 必须来自 `task.status` 里该步骤的 `evidence[].call_id`，不能编造 |
| 角色策略 | 游戏团队 `orchestrator`、`designer`、`level`、`engineer`、`qa` 都放行 `playtest.run`；`qa` 的 `runtime.*` 不覆盖 `playtest` family，因此必须单独放行 |
| 系统提示 | 明确要求可玩行为用 `playtest.run` 的 wait/input/command + `expect`，不要用桌面键鼠；成功调用才能作为 `task.verify` 证据 |

模型可见的步骤字段已经写进工具契约：`wait`（frames/milliseconds/signal）、`input`（action/key/mouse）、`capture`、`command`（command/args/expect）、`step`。`task.plan` 与 `task.verify` 的嵌套对象字段也写进了参数说明，减少模型靠错误重试猜 schema。

验收：

- `tests/g236_playtest.py --headless` **30/30**：在原有 18 项之外，新增“计划命名 `playtest.run` → 成功调用进入步骤 evidence → `task.verify` 用该 call_id 收口到 done”。
- `tests/g236_playtest_model.py --headless --settings-file ...` **22/22**：真实模型自己调用 `task.plan`、生成 5–7 个可玩步骤、调用 `playtest.run`，再调用 `task.verify`；实测任务状态 `done`、`acceptance_passed=1`，断言 `coins=3 / at_goal=true / done=true`。证据见 [playtest-model.txt](evidence/g236/playtest-model.txt)。
- 游戏团队角色可见性：`tests/g161_game_team.py` **111 项全过**，其中 `producer_has_playtest`、`designer/level/engineer/qa_has_playtest.run` 均通过；同时把过期的 Workbench 标签期望从“差异”修正为当前“审阅”。证据见 [g161-game-team.txt](evidence/g236/g161-game-team.txt)。

边界：`playtest.run` 仍是 T3，真实模型调用会进入审批；本轮验收用测试 harness 的 `approve` 放行，不改变产品的人工审批策略。模型生成的是步骤与断言，不是任意 GDScript；游戏仍需注册可查询命令，模型不能凭空读内部变量。
