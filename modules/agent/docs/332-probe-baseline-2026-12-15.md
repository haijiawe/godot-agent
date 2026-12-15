# 332 全量探针基线（2026-12-15）

第一次把 `modules/agent/tests` 全量按顺序跑完（一次一个引擎进程）。这不是通过率公告，是**红名单台账**：31 条红，按成因分了四类，后续按类推进。

## 怎么跑的

```powershell
cd modules\agent
python tests\run_all.py -j 1 --timeout 180 `
  --report C:\Users\MSUser\AppData\Local\Temp\full-sweep.json `
  --exe ..\..\bin\godot.windows.editor.x86_64.console.exe
```

`-j 1` 是硬要求：每个探针都是一整个引擎进程，并行会互相踩外置桥和 APPDATA。`--timeout 180` 对 252 条探针够用，只有真等模型的那几条会顶到上限。

## 结果

```
RUN_SUMMARY=201/252 failed=31 skipped=20
```

- 201 PASS
- 31 FAIL
- 20 SKIP（都是显式 `PROBE_SKIP`：需要真实模型端点、导出模板、`--seconds` 浸泡参数或 npx 缓存）

## 红名单与分类

### A. 需要外部服务，本机没有（不是产品问题，应改成 SKIP）

| 探针 | 现象 | 处理方向 |
| --- | --- | --- |
| `g291_agent_game` / `g296_team_game` | 180s TIMEOUT | 需要 OpenAI 兼容中继 `http://127.0.0.1:3425/v1/chat/completions`；没有就 `PROBE_SKIP` |
| `g323_chat_fold` | 180s TIMEOUT | 与 g316–g328 同族 headful 聊天探针，但没接 `live_endpoint_problem()` 守卫，漏了 |
| `g401_mcp_real` / `g402_mcp_ui` | npx 缓存里没有 `@modelcontextprotocol/server-filesystem` | 环境缺失，应 SKIP 并提示安装命令 |
| `real_model_e2e` | `missing API key` | 本来就需要 `REAL_MODEL_API_KEY`，应 SKIP |
| `g76_tools` | `git.status: git executable is not available` | 本机 PATH 里没有 git（装在 `D:\Dev\Git`），引擎子进程看不到 → 跑套件时要把 git 加进 PATH，或让探针 SKIP |

### B. 外置桥路（客户端/连接层，怀疑真 bug）

| 探针 | 现象 |
| --- | --- |
| `g287_resource_validate` | `bridge busy: client limit reached` |
| `g313_scene_list` | `ConnectionResetError 10054` |
| `g13_external_robust` | `external bridge closed the connection` |
| `g330_exec_bridge` | `exec.run` 期间 0 次状态采样应答 |

四条都指向"外置桥的客户端名额与连接生命周期"。`bridge busy: client limit` 在整轮顺序跑的后半段出现，最可能是前面的探针把客户端口占满了没还——这一点必须查清是残留还是限额太小。

### C. 行为/断言类（需要逐条看现场）

`g100_playthrough`、`g100_vertical_slice`、`g10_task_verify`、`g115_multi_client`、`g146_external_policies`、`g173_chat_model_picker`、`g236_llm`、`g266_build_chain`、`g267_gdextension_build`、`g3b_smoke`、`g404m_skills_model`、`g406_exec_run`、`g411_skill_packs`、`g60_editor_additive_select`、`g78r_release`、`g8_editor_task`、`g99_llm_vision`、`g9_task_loop`、`g314_ecology`、`g315_chat_ui`

其中几条已经能看出方向：

- `g266` / `g267` 都是 `engine.build: engine build pipeline could not be resolved`（`config_path` 为空），和本机没有 scons/git 的 PATH 高度相关，先修环境再判。
- `g115_multi_client` 是 `scene.query: there is no edited scene`——探针没开场景就查节点，属探针前提缺失。
- `g60_editor_additive_select` 是 2D 框选命中判定，先看是不是坐标/缩放口径变了。

### D. 已知长期项

`g81_export_agent` 长期 SKIP（依赖运行时桥接从编辑器里拆出来），本轮不动。

## 下一步顺序

1. **先把 A 类清零**：把该 SKIP 的补上守卫，判据和 g316 那一批一致（读 settings → 2 秒 TCP 探活 → 不通报原因）。这一类的价值是让"红"重新等于"产品有问题"。
2. **再查 B 类**：`client limit reached` 是四条里最刺眼的，一个桥被顺序跑满名额说明名额没随连接释放。
3. **最后逐条过 C 类**：每条都按"先看现场日志、再看是断言过期还是产品错"的顺序，不做批量改断言。

## 说明

这份文件是当轮快照。红名单里的条目修完就在下文追加结论，不回头改这份表——历史上的红也是证据。