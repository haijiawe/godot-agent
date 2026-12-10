# G235 真实模型大场景：400 兄弟 + 12 层深链

> 结论：真实模型不只会读小夹具。把 `main_scene.tscn` 换成 400 个 `N*` 兄弟、`Target_237` 和 12 层 `Deep` 链后，模型仍能通过 `scene_query` 读到 `children_count=401`，并在工具回包被截断时自己收窄查询范围。

## 1. 场景与开关

| 项 | 值 |
|---|---|
| 开关 | `tests/real_model_e2e.py --bigscene --nodes 400` |
| 宽场景 | `Main/Big` 下 `N000..N399` 共 400 个 `Node3D`，另有 `Target_237` |
| 深链 | `Main/Deep/Level01/.../Level12`，超过 `scene.query` 的 `depth` 上限 8 |
| 保留内容 | 原夹具的 `Box`、红色材质、`notes.txt`、`project.godot` 不变 |
| 生成方式 | 测试复制夹具后直接写 `.tscn`；不通过 400 次工具调用建节点，避免把上下文测试变成写入吞吐测试 |

## 2. 判据

| 检查 | 判据 |
|---|---|
| `big_done` | LLM 回合以 `done` 结束 |
| `big_tools` | 至少 1 次工具调用 |
| `big_children_count` | 探针直接读 `Big.get_child_count()`，必须等于 `N + 1`（400 个 `N*` + `Target_237`） |
| `big_answer` | 模型回答里出现真实子节点数 `401` |

模型自述不作数；`big_children_count` 由 Godot 场景树直接核对。`scene_query` 的大回包会触发截断，模型必须自己改成 `root=/root/Main/Big` 或降低 `depth` 重新查询——这正是大场景要压的路径。

## 3. 本机结果

环境：本地网关 `http://127.0.0.1:3425/v1`，模型 `auto/deepseek-v4.1-flash`；key 只进子进程环境，不写入仓库、命令行或日志。

| 运行 | 结果 |
|---|---|
| 小场景六任务 + 中文对话 + 旋转 + 长程 | **30 checks / 0 FAIL**，`REAL_RESULT=PASS`；`chat_chinese` 回答“可以，我能用简体中文和你对话。” |
| `--bigscene --nodes 400` | **34 checks / 0 FAIL**，`REAL_RESULT=PASS`；`REAL_CASE=big_count` 回答 `401` |
| `--headful --vision` | **36 checks / 0 FAIL**，`REAL_RESULT=PASS`；模型回答“红色”，断言同时接受 `red` / `红` |

大场景运行中，模型先看到 `scene_query` 的大回包被截断，随后主动改用更窄的 `root`/`depth` 查询；`big_count` 回合 `tool_calls=1`、`status=done:stop`。

## 4. 复现

```powershell
$env:REAL_MODEL_API_KEY = "<本机网关 key>"
D:\Dev\Python315\python.exe tests\real_model_e2e.py `
  --endpoint http://127.0.0.1:3425/v1 `
  --model auto/deepseek-v4.1-flash `
  --bigscene --nodes 400
```

不带 `--bigscene` 时仍跑原六任务小场景；带 `--vision` 时再加截图题，且必须 `--headful`。

## 5. 边界

- 400 个兄弟低于 `scene.query` 的 2000 节点硬上限。G0 契约测试已补一条 `bench_2001.tscn`（根 + 2001 子节点 = 2002）：`scene.query` 必须返回 `too_large`、`node_count=2002`、`limit=2000`；编辑中场景的超限路径仍未单独构造。
- 20 个发布任务已在 400 节点大场景下完整重跑（`tests/g78r_release.py --bigscene --nodes 400`，20/20 + 1 恢复 + 1 审批，`G78R_FAILURES=0`），见 [153-g78r-release-quality.md](153-g78r-release-quality.md) §6.1。
- 本地网关必须由用户自己启动；这不是公网服务，也不应该把 key 或网关地址提交到仓库。
