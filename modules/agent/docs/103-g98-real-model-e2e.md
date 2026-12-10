# G98 真模型端到端验收：`tests/real_model_e2e.py`

> 状态：**G98 完成**。2026-12-03 用 `auto/deepseek-v4.1-flash` 连续 3 次 headless 通过、另 1 次 `--headful` 通过，每次 27 项断言 0 失败。
> G99 在其后追加 opt-in 的 `--headful --vision` 第 7 任务：模型只调用 `editor_view` 截图，`include_image` 由视觉循环自动补齐；模型从红色 `Box` 截图回答颜色，33 项 0 失败，见 [104-g99-llm-vision.md](104-g99-llm-vision.md)。
> 这是 G5 的 opt-in 补充，不替代 G5 的本地 mock；它需要外部 OpenAI 兼容网关。

## 1. 为什么单独做一层

G5 的 SSE 测试证明了协议、工具循环和上下文裁剪，但模型本身是脚本。G98 让真实模型在真实编辑器里完成六类任务，所有判据由探针读 `AgentHost`/编辑场景后给出，不采信模型自述。

覆盖：

1. 读文件并回答精确值；
2. 在工程里搜索唯一标记；
3. 查询 `.tscn` 的节点树；
4. 写场景、从编辑场景回读、撤销；
5. 选中 3D `Box` 并调用确定性 rotate gizmo，回读旋转、撤销；
6. 一次 `scene_mutate` 创建两个带位置的节点，回读位置、撤销。

## 2. 夹具与密钥边界

夹具：`tests/fixtures/real-model-project/`

| 文件 | 作用 |
|---|---|
| `project.godot` | 工程名 `Real Model Fixture`，主场景 `res://main_scene.tscn`，启用探针插件 |
| `main_scene.tscn` | `Main` (Node3D) + `Box` (MeshInstance3D，红色材质，供视觉任务回答颜色) |
| `notes.txt` | `REAL_MODEL_MARKER=ORANGE_LANTERN_42` |
| `addons/real_model_probe/plugin.gd` | 六任务探针 + opt-in 视觉任务，所有断言在引擎内执行 |
| `addons/real_model_probe/plugin.cfg` | 插件描述 |

`real_model_e2e.py` 把夹具复制到 `%TEMP%\real-model-e2e-*\project`，通过子进程环境传：

- `REAL_MODEL_ENDPOINT`
- `REAL_MODEL_API_KEY`
- `REAL_MODEL_NAME`

密钥不写命令行、不写仓库、不写日志。`--key` 缺省读 `REAL_MODEL_API_KEY` 或 `OPENAI_API_KEY`。

## 3. 六任务与判据

| 任务 | 模型要做的事 | 独立判据 |
|---|---|---|
| `read_project` | 读 `project.godot` 并回答工程名 | 回答包含 `Real Model Fixture`，且至少 1 次工具调用 |
| `search_needle` | 搜索 `ORANGE_LANTERN_42` 并回答文件 | 回答包含 `notes.txt`；探针源码把 needle 拆开，避免自身命中 |
| `query_scene` | `scene_query` 读取 `res://main_scene.tscn` | 回答同时包含 `Main`、`Box` |
| `create_node` | `scene_open` → `scene_mutate` 创建 `/root/Main/AgentProbe` → `scene_query` 编辑场景 | 编辑场景里确实存在 `AgentProbe`，`editor.undo` 后消失 |
| `rotate_box` | 预选 `Box` 后调用 `editor_view action=rotate space=3d axis=x rotation_degrees=30` | `Box.rotation_degrees.x` 绝对值在 `30±2`，撤销后回到 0 附近 |
| `long_horizon` | 一次 `scene_mutate` 创建 `AgentRoot`/`AgentChild` 并设置位置 | 两个节点位置分别等于 `(1,2,3)`/`(-1,0,2)`，撤销后消失 |

共 27 个 `REAL_CHECK`：`host_present`/`configured` 2 + 读 3 + 搜索 3 + 查询 3 + 创建 5 + 旋转 5 + 长程 6。

### 3D 任务的口径

`rotate_box` 在探针里先 `editor_selection` 选中 `Box`，再把 LLM 的 `max_steps` 收到 1，只要求模型发出 rotate 动作。这样做的原因不是放宽判据，而是避开 `auto` 网关在长/并行工具历史上的 HTTP 400：

- 判据看**场景变换**，不看模型是否在最后一条消息里复述角度；
- `rotate_answer` 只做弱检查：文本为空或含 `30` 都行；
- 如果模型把 30° 叠了两次，`abs(x)` 会变成 60，`rotate_applied` 仍会失败；
- undo 后 `x` 必须回到 0 附近，单独一条断言防止“只测了写、没测回退”。

这是当前网关条件下的最小可靠口径；G97 的 21 项确定性 gizmo 测试仍负责 rotate/scale drag 的完整语义。

## 4. 运行

```powershell
$env:REAL_MODEL_API_KEY = "<api-key>"
D:\Dev\Python315\python.exe tests\real_model_e2e.py `
  --endpoint http://127.0.0.1:3425/v1 `
  --model auto/deepseek-v4.1-flash
```

可选：

```powershell
--headful            # 真窗口，默认 --headless
--vision             # 追加截图视觉任务，必须与 --headful 同用
--keep               # 保留临时工程与日志，打印 REAL_PROJECT
--timeout 300        # 整个编辑器进程的超时秒数
--exe <path>         # 替换编辑器二进制
```

退出码：`0` 全部通过；`1` 任意断言失败、超时或缺少 PASS 标记；`2` 缺二进制/夹具/密钥。

## 5. 实测证据

三次 headless 连续运行，均为 `REAL_FAILURES=0` / `REAL_RESULT=PASS`；另一次 `--headful` 同样 27/0：

| 运行 | 日志 |
|---|---|
| 1 | `%TEMP%\real-model-e2e-e4g21usy\real-model.log` |
| 2 | `%TEMP%\real-model-e2e-u90tonzb\real-model.log` |
| 3 | `%TEMP%\real-model-e2e-8eqw6k4c\real-model.log` |
| 4（headful） | `%TEMP%\real-model-e2e-hs3t6cug\real-model.log` |

同轮 `python tools/check.py`：117 个产品工具 / 12 个能力位 / 109 个 Python 文件，0 error。

## 6. G99 视觉扩展

`--headful --vision` 在原有六任务后追加 `chat_chinese`（纯中文对话）与 `vision_box`：

`chat_chinese` 直接用中文问“你能用中文和我对话吗？”，要求不调用工具；探针断言回合完成、`tool_call_count=0`、回答含 CJK 字符。视觉任务步骤：

1. 探针选中 `/root/Main/Box` 并 `editor.view action=focus`；
2. 模型调用 `editor_view`：`action=screenshot, space=3d, view=current, save_to=user://agent/shots/real-vision.png, max_width=640`；提示词不要求 `include_image`；
3. 引擎在视觉开启时自动给截图补 `include_image=true`，把 PNG 作为 `image_url` 放进下一请求；
4. 模型回答 Box 颜色；探针独立检查 `images_sent>=1`、`images_dropped=0`、截图文件存在、回答含 `red`/`红`。

视觉新增 6 项 `REAL_CHECK`；当前总计：小场景 **30/0**、大场景 **34/0**、视觉 **36/0**。实测 `auto/deepseek-v4.1-flash` 在本机网关下中文对话回答“可以，我能用简体中文和你对话。”，视觉回答“红色”，`REAL_FAILURES=0`（日志 `%TEMP%\real-model-chinese-vision.out`）。headless 不能截图，因此 `--vision` 不带 `--headful` 会直接以退出码 2 拒绝。

## 6.1 G235 大场景扩展

`--bigscene --nodes 400` 把复制后的 `main_scene.tscn` 换成 400 个 `N*` 兄弟、`Target_237` 和 12 层 `Deep` 链，再追加 `big_count`：模型必须用 `scene_query` 读 `/root/Main/Big`，探针直接核对 `children_count=401`。2026-12-07 本机网关 `auto/deepseek-v4.1-flash`：小场景 30/0、大场景 34/0，均 `REAL_RESULT=PASS`（含中文对话 `chat_chinese`）。详见 [244-g235-real-model-bigscene.md](244-g235-real-model-bigscene.md)。

## 7. 已知边界

| 边界 | 说明 |
|---|---|
| 外部网关 | 测试需要可达的 OpenAI 兼容 `/v1/chat/completions`；CI 不跑它，避免把外部额度/网络故障当成仓库红灯 |
| `auto` 的 400 | 长工具链或一条 assistant 消息里混用多个工具时，WorkBuddy 可能回 `tool calls and tool results do not match`；3D 任务因此用单步预算 |
| 其他模型 | `opendesign/deepseek-v4.1-flash` 当前回 HTTP 402 `insufficient_balance`；`auto/hy4flash-free` 能完成读/写/长程，但 3D rotate 未稳定通过 |
| 视觉 | G99 起引擎内 LLM 循环已支持：视觉开启时模型调用 `editor.view action=screenshot` 会自动补 `include_image=true`，`extract_tool_image()` 生成请求级 `image_url` 消息；多图按 `max_images_per_step` 在入队时裁剪；`llm_state.images_sent/images_sent_last/images_dropped` 可核对。默认任务不发图；`--vision` 必须配 `--headful`，headless 截图仍 `no_render_output`。详见 [104-g99-llm-vision.md](104-g99-llm-vision.md) |
| `scene_query` | 带 `scene_path` 读磁盘 `PackedScene`（`source=packed_scene`）；不带才读编辑场景（`source=edited_scene`，有 `scene_version`）。创建/旋转任务都按后者复核 |
| 场景保存 | 所有写任务都不保存；只验证编辑场景内存态与 undo，不验证 `.tscn` 落盘 |
| 收尸 | `.console.exe` 会派生真实编辑器子进程，超时/结束都走 `taskkill /PID <pid> /T /F`，避免端口与工程目录被占用 |
