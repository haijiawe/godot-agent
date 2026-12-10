# G275 真实模型最小 3D/2D 生成验收

> 结论：真实模型能在当前 Godot 工程里从自然语言规格生成并保存一个最小 3D 场景（`Node3D` + `BoxMesh` + `Camera3D` + `DirectionalLight3D`）和一个最小 2D 场景（`Node2D` + `ColorRect`）。验收不读模型自述：探针把保存后的 `.tscn` 用 `CACHE_MODE_IGNORE` 重新加载，直接检查节点、资源与矩形；两题合计 17 项生成判据全 PASS。

## 1. 开关与规格

| 项 | 值 |
|---|---|
| 开关 | `tests/real_model_e2e.py --headful --generate` |
| 3D 目标 | `res://agent_min_3d.tscn`：根 `Node3D` `AgentMin3D`；`Box`（`MeshInstance3D`，`BoxMesh`，position `[0,1,0]`）；`Camera3D`（position `[0,2,4]`）；`Sun`（`DirectionalLight3D`） |
| 2D 目标 | `res://agent_min_2d.tscn`：根 `Node2D` `AgentMin2D`；`Panel`（`ColorRect`，position `[80,80]`，size `[160,120]`，color 青色） |
| 不允许 | 修改 `res://main_scene.tscn` |
| 审核层 | `scene.save` 有意走确认门；探针只对“生成测试”自动批准 `scene.save`，随后 `llm_keep_writes()` 应用暂存场景，再读磁盘 |
| 缓存 | 重新加载必须用 `ResourceLoader.CACHE_MODE_IGNORE`，否则会读到保存前的旧 `PackedScene`（见 AGENTS §7.65） |

探测流程：`scene.create` → `resource.mutate`（仅 3D，创建 `BoxMesh` handle）→ `scene.mutate`（创建节点和属性）→ `scene.save`。2D 第一版测试用 `ColorRect` 而不是 `Polygon2D`，因为 `scene.mutate` 当前没有 `PackedVector2Array` 属性分支，直接写 `Polygon2D.polygon` 会丢参数。

## 2. 判据

| 检查 | 判据 |
|---|---|
| `generate_3d_done` / `generate_2d_done` | LLM 回合以 `done` 结束 |
| `generate_3d_tools` / `generate_2d_tools` | 工具调用数分别 ≥ 4 / ≥ 3 |
| `generate_3d_saved` / `generate_2d_saved` | 目标 `.tscn` 存在 |
| `generate_3d_root` / `generate_2d_root` | 重新加载后根节点名分别为 `AgentMin3D` / `AgentMin2D` |
| `generate_3d_mesh` | 根下存在 `MeshInstance3D`，且 `mesh is BoxMesh` |
| `generate_3d_camera` / `generate_3d_light` | 根下存在 `Camera3D` / `DirectionalLight3D` |
| `generate_2d_panel` | 根下存在 `ColorRect`，`size.x ≥ 100` 且 `size.y ≥ 60` |
| `generate_2d_color` | `ColorRect.color.a > 0.5` |
| `generate_3d_answer` / `generate_2d_answer` | 模型最终回答包含目标路径 |
| `generate_3d_shot` / `generate_2d_shot` | 真窗口下截图文件存在；headless 跳过截图但保留结构判据 |

模型自述只作为最后一项文字判据；节点、资源、矩形和文件是否存在全部由探针在引擎内直接核对。

## 3. 本轮发现并修复的问题

第一次 3D 生成在结构上已经成功（`Box`、`Camera3D`、`Sun` 和保存文件都在），但模型在 `scene.save` 被确认门暂停、探针批准后，下一请求收到网关 HTTP 400：

```
WorkBuddy: tool calls and tool results do not match,
please start a new conversation and retry
```

原因不是模型乱写，而是完成的 SSE 流在确认暂停期间仍会被 `poll()` 观察到 `PHASE_DONE`；批准后 `_finish_stream()` 再次追加同一批 assistant tool_calls（同一个 `scene.save` call id），历史里于是出现两条连续 assistant 消息、只有一条 tool 结果。修复：

- `LlmAgent` 增加 `stream_done_handled`；
- `_finish_stream()` 每个请求只处理一次，下一次 `_start_request()` 时复位；
- 这样确认暂停后的旧流不会重复追加 assistant/tool 批次。

修复后 3D 生成回合 `tool_calls=7`、`phase=done`、`status=done:stop`，模型正常给出最终总结。

另一个测试侧问题是 2D 模型看到 `scene_save` 返回 `staged=true` 后试图再次保存和验证，触发第二轮审批并超时。生成测试现在在提示词里明确“`staged=true` 是审核层正常结果，不要重复保存”，并在 `_ask` 返回后对仍处于 `waiting_approval` 的会话调用 `llm_cancel()`，再应用暂存文件，避免测试把真实审核行为误判为生成失败。

## 4. 本机结果

环境：本地网关 `http://127.0.0.1:3425/v1`，模型 `auto/deepseek-v4.1-flash`，key 只进子进程环境，未写入仓库、命令行或日志。

| 运行 | 结果 |
|---|---|
| `--headful --generate`（含 7 个基础用例） | **0 FAIL，`REAL_RESULT=PASS`**；3D `tool_calls=7`、2D `tool_calls=4` |
| 3D 生成判据 | 9/9 PASS（含节点、`BoxMesh`、相机、灯光、保存、最终回答、截图） |
| 2D 生成判据 | 8/8 PASS（含根、`ColorRect` 尺寸/颜色、保存、最终回答、截图） |
| 生成场景 | `docs/evidence/g275/agent_min_3d.tscn`、`docs/evidence/g275/agent_min_2d.tscn` |
| 截图 | `docs/evidence/g275/g275-generated-3d.png`、`docs/evidence/g275/g275-generated-2d.png` |

3D 截图里是灰色 `Box` 落在网格地面上的透视画面，2D 截图里是左下青色的 160×120 矩形，与生成规格一致。

## 5. 复现

```powershell
$env:REAL_MODEL_API_KEY = "<本机网关 key>"
D:\Dev\Python315\python.exe tests\real_model_e2e.py `
  --endpoint http://127.0.0.1:3425/v1 `
  --model auto/deepseek-v4.1-flash `
  --headful --generate
```

`--generate` 是追加项：默认 7 个基础用例仍然会跑；不带 `--headful` 时截图判据自动跳过，结构判据仍然有效。

## 6. 边界

- 这是**最小生成**验收，不是完整游戏工程生成：3D 只有一个 `BoxMesh`，2D 只有一个 `ColorRect`，不覆盖材质、脚本、动画、物理或导入资源。
- 测试对 `scene.save` 自动批准，是为了让探针在无人值守时推进；产品路径仍然是用户逐次审批，`staged=true` 时由 `llm_keep_writes` 对应界面的“保留改动”。
- 仅在本机网关的一次运行上验证真实模型；不同模型/网关的停止策略与工具调用习惯可能不同。
- 2D 第一版不使用 `Polygon2D`，因为 `scene.mutate` 尚无 `PackedVector2Array` 分支；这是当前工具面的已知边界，不是本测试的通过项。
