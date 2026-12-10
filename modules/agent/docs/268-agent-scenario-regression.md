# Agent 场景全量回归（2026-12-09）

本轮在 `godot-agent-v2-wt` 的 v2 工作树上，用真实编辑器进程、真实工具分发、真实审批与真实文件落盘跑 Agent 场景矩阵。先跑 mock SSE 的确定性矩阵，再补真实模型和真窗口按钮两次验证；两类结果分开标注，不混说。

## 1. 结果

| 场景 | 覆盖 | 结果 |
|---|---|---|
| 静态契约 | 工具 / 能力位 / 岗位范围 / Python 语法 | `check.py` OK：122 工具、23 岗位、57 个包（51 共享 + 6 专属）、194 个 Python 文件 |
| 基础 LLM 循环 | 读、查场景、诊断、搜索、符号、两步链、未知工具恢复、无工具回答、临时失败重试 | G5 `PASS`（10 个任务 + 1 个重试用例） |
| Workbench 外壳 | 聊天、历史抽屉、工作台上下文视图、真实输入框 | G6 `PASS` |
| 人工审批 | 批准 / 拒绝 / 取消、写前不落盘、批准后重试 | G72 `PASS` |
| 真窗口审批按钮 | 真实编辑器窗口、鼠标点击“允许一次 / 拒绝”、审批卡片截图 | G72 68/0，`g72-headful-buttons.png` |
| 递归子代理 | 父派子、深度限制、子代理只读工具范围 | G150 `PASS`，父 122 / 子只读 34 |
| 受控写团队 | 团队写入、父代理逐次批准、拒绝与回读 | G159 91/0 |
| 23 岗位团队 | 角色目录、派工、工具边界、报告聚合 | G161 250/0，23 次 mock 请求 |
| 逐岗位真实写 | 22 个成员岗位各写一次并回读 | G167 190/0，47 次 mock 请求 |
| 持久团队 | 团队状态、历史、跨重启投影、工作模式 | G164 52/0（14 + 21 + 17） |
| 团队队列 | 6 任务 4 并发、排队、自动领取、重启续跑 | G165 54/0（26 + 28） |
| 团队端到端 | `orchestrator` → `godot` 写四文件 → `qa` 真跑游戏 → 负责人复验 | G269 45/0，4 次 mock 请求 |
| 团队异常 | 只读越权、审批拒绝、超时、取消、路径逃逸、批量后段失败、目录写失败、并行派工、报告 | G270 56/0（danger），同套再跑 `write` 档 56/0 |
| 嵌套与恢复 | depth 1 派 depth 2、孙代理超时、强杀编辑器后 `interrupted` | G271 20/0（14 + 6） |
| 真实模型基础 | 真实网关 `auto/deepseek-v4.1-flash`：读写、搜索、场景、创建/撤销、旋转/撤销、长任务、中文 | 30/0 |
| 真实模型团队 | 真实模型父代理选 `designer`、派子代理、子代理真实读工程并回报 | 39/0，`sub-1` done / 2 工具调用 |

## 2. 本轮发现并修复

### 2.1 团队队列 UI 停在派工瞬间

`agent.team action=enqueue` 通过 `_start_queued_team_task()` 启动子代理，但结束后没有刷新停靠面板。面板可能停在派工中途的“4 运行 / 3 排队 / 3 历史”快照，真实队列其实已经是“4 运行 / 2 排队”。

修复：`llm_team_enqueue()` 在整批派工结束后调用 `_refresh_dock()`，让状态栏以最终队列为准。修复后 G165 从 2 项失败变为 54/0。

### 2.2 HTTP 200 的 SSE error 帧不重试

兼容网关常在 HTTP 200 的 SSE 里发 `{"error":...}`。旧判定只看 HTTP 状态，200 被视为非瞬时错误，导致无正文、无工具调用的失败直接进 `failed`，违反 G5 的“无正文流失败重试一次”契约。

修复：`http_status == 200` 且流错误非空时也按可重试的预内容失败处理；4xx 鉴权/参数错误仍不重试。修复后 G5 `PASS`，`retry_count=1`。

### 2.3 G165 测试删错用户目录

`project.godot` 设置了 `use_custom_user_dir=true`，`user://` 实际在 `%APPDATA%\g165_team_queue_probe`；驱动却删 `%APPDATA%\Godot\app_userdata\...`，跨轮 ChatStore 会残留。已改为按 Godot 的自定义用户目录规则清理，Windows / Linux 都给出对应路径。

### 2.4 真窗口按钮与真实模型追加验证

- G72 用 `--shot` 启动真实编辑器窗口，截图确认审批卡片可见；探针再用真实鼠标按下/抬起事件点“允许一次”和“拒绝”，不是直接调 `llm_approve`。允许后补 `llm_keep_writes()` 落盘并核对内容；拒绝后核对文件不存在。68 项 0 失败。
- `real_model_e2e.py` 连本机 `http://127.0.0.1:3425/v1` 的 `auto/deepseek-v4.1-flash`，基础六任务 30/0；`--team` 再跑一次 39/0，父代理真实选 `designer` 并 spawn 出 `sub-1`，子代理真实读 `project.godot` 后回报项目名。
- 真实模型旋转用例两次都以 `max_steps` 结束、没有收尾正文，但旋转已发生、撤销已恢复，功能性判据仍通过；这是体验层面的残余问题，不把它写成“完美完成”。

## 3. 边界

- mock 矩阵（G5 / G6 / G72 / G150 / G159 / G161 / G164 / G165 / G167 / G269 / G270 / G271）证明协议、工具分发、审批、文件与进程链路；真实模型只跑了本机网关的一种模型一次，不代表所有提供商。
- 真窗口审批已覆盖按钮点击；G6 的窗口交互仍是既有 headless 覆盖，不是每个页面都做了真窗口点击。
- G270 的目录写失败只验证失败清理，不是磁盘满、权限拒绝或设备掉线的真实 I/O 故障注入。
- G271 暴露的 `agent.wait` 非阻塞快照语义仍未改；父代理需要自己轮询，快速轮询可能耗尽 `max_steps`。

## 4. 复现

```powershell
cd E:\GitHub\我的项目\godot-agent-v2-wt
D:\Dev\Python315\python.exe tools\check.py
D:\Dev\Python315\python.exe tests\g5_llm.py
D:\Dev\Python315\python.exe tests\g6_workbench.py
D:\Dev\Python315\python.exe tests\g72_approval.py
D:\Dev\Python315\python.exe tests\g72_approval.py --shot docs\evidence\g272\g72-headful-buttons.png
D:\Dev\Python315\python.exe tests\real_model_e2e.py --endpoint http://127.0.0.1:3425/v1 --key local-test --model auto/deepseek-v4.1-flash
D:\Dev\Python315\python.exe tests\real_model_e2e.py --endpoint http://127.0.0.1:3425/v1 --key local-test --model auto/deepseek-v4.1-flash --team
D:\Dev\Python315\python.exe tests\g150_subagents.py
D:\Dev\Python315\python.exe tests\g159_write_team.py
D:\Dev\Python315\python.exe tests\g161_game_team.py
D:\Dev\Python315\python.exe tests\g164_persistent_team.py
D:\Dev\Python315\python.exe tests\g165_team_queue.py
D:\Dev\Python315\python.exe tests\g167_team_writes.py
D:\Dev\Python315\python.exe tests\g269_team_task.py
D:\Dev\Python315\python.exe tests\g270_team_edge.py --tier danger
D:\Dev\Python315\python.exe tests\g270_team_edge.py --tier write
D:\Dev\Python315\python.exe tests\g271_nested_edge.py
```

证据日志在 `docs/evidence/g272/`。构建日志在 `%TEMP%\agent-scenarios\build.log` 与 `build2.log`。
