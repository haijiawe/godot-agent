# 342 真实模型探针收尾与 next-step 队列下发修复

在 340/341 把隔离环境、`--settings-file` 和截图路径修顺后，逐条单跑（`run_all.py -j 1`，一次只起一个 Godot）清掉剩余可解 SKIP。

## 一、探针与引擎修复

- `g319_chat_think` / `g320_chat_chrome` / `g323_chat_fold`：`editor.ui_query` 按子串匹配会把 ActivityLog 一并返回，探针原来取 `nodes[0]` 误中日志节点。统一改成 `limit=1000` 后按 `node.name.startswith(prefix)` 过滤；`g320` 首回合改为必须调用 `workspace.read`（原提示让模型在工具未加载时调 `editor.ui_query`，失败回合按设计不折叠）；折叠判据改看节点 `visible` 属性，实时态接受中英文。
- `g321_retry`：原来固定等 2.5s / 6s 就断言重试行与错误卡；死端点握手超时本身约 5s，重试窗口会错过。改为每 0.5s 轮询最多 40s：必须观测到 `RetryRow`/`RetryText`，再观测到 `ErrorTitle`。
- `g327_chat_queue`：修真实产品缺陷——运行中追加的消息走 next-step steering 队列，但自动 flush 的触发条件只看 `chat_queue`。改为 `chat_queue` 或 `chat_steer_queue` 非空都触发 `_flush_chat_queue`，回合结束后下一问真正下发并回答；状态栏文案同时接受 `queued` 与现行 `next step`。
- `g328_verbose`：探针自己把隔离设置里的 `agent/llm/view_mode` 设为 `verbose`，不再依赖用户本机设置。
- `g236_playtest_model`：提示词明确禁止读项目文件 / 调无关工具、提示先 `tool_search`、强调必须实际调用 `task.verify`；步数预算 8 → 14。
- `g101` 夹具与探针（承接上一轮未提交）：难度参数平衡、退出音频/资源清理、`--seconds` 默认 480、headless 默认 `--fixed-fps 60`、`g101_autoplay` 支持导出包回退与 `G101_FIXED_FPS`。
- `real_model_e2e` 夹具：工具名改为真实点号名、`auto_approve=true`、旋转任务步数预算 4 与 `tool_search` 提示。

## 二、实跑证据（隔离 APPDATA + 真实网关种子）

| 探针 | 结果 |
| --- | --- |
| `g316_chat_live` | PASS 74.1s |
| `g317_chat_tools` | PASS 122.2s |
| `g318_chat_editor_receipt` | PASS 27.3s |
| `g319_chat_think` | PASS 1/1 |
| `g320_chat_chrome` | PASS 1/1（34.0s） |
| `g321_retry` | PASS 24.3s |
| `g322_retry2` | PASS 10.8s |
| `g323_chat_fold` | PASS 39.7s |
| `g324_chat_polish` | PASS 161.6s |
| `g325_chat_table` | PASS 24.1s |
| `g326_chat_nav` | PASS 31.6s |
| `g327_chat_queue` | PASS 24.3s |
| `g328_verbose` | PASS 22.1s |
| `g236_playtest_model` | PASS checks=21（86.4s） |
| `g101_playthrough` | 9/0 PASS |
| `g101_autoplay` | 12/0 PASS（fixed-fps 与真实窗口各复跑过） |
| `g101_export` | 16/0 PASS |
| `real_model_e2e` | PASS（`auto/deepseek-v4.1-flash`） |

## 三、边界

- 仍不默认进全量回归：`g291_agent_game` / `g296_team_game` 是 `--manual` 的 20–40 分钟真模型长跑（用户明确排除）；真实模型探针在无 `AGENT_PROBE_LLM_SETTINGS` 的本机隔离环境仍会 SKIP。
- `g81_export_agent` 仍是架构缺口：`modules/agent/config.py` 的 `can_build()` 在导出模板构建直接返回 `editor_build`，模板不编 agent 模块（见 docs/310）。
- 本机 `%TEMP%\probe-live-settings.tres` 只是临时种子，不入库；引擎 C++ 改动仅 `ui/agent_dock.cpp` 一行触发条件，已重编 `bin\godot.windows.editor.x86_64.console.exe`。
