# 312 · 恢复出来的成员为什么白等 20 秒：失效端点 + 没有握手超时

## 1. 症状

`g165_team_queue` 的 phase 2（编辑器重启后自动续跑队列）稳定红，两个恢复出来的成员都写：

```
"status":"timeout","error":"subagent exceeded 20000 ms","steps":0,"tool_calls":0,"text":""
```

`attempts=2`（重派一次还是 20 秒超时），mock 每请求只延迟 1.2 秒且是 `ThreadingHTTPServer`，所以不是 mock 慢。

## 2. 打点得到的三条事实

给 spawn、配置、超时三处临时加打点（跑完已删）后，phase 2 的日志是：

```
cfg child=sub-1 endpoint=http://127.0.0.1:60215/v1/chat/completions
spawn=sub-1 ask_ok=true phase=streaming tools=5
cfgpush sub=sub-1 endpoint=http://127.0.0.1:60229/v1/chat/completions
timeout child=sub-1 phase=streaming steps=0 tools=0 last= status=configured
```

配合 mock 侧：phase 1 端口 60215（6 个请求），phase 2 端口 60229（**0 个请求**）。

- 成员是**用上一个进程的端点**（60215，早已关闭）起来的：恢复发生时 `llm_config_cache` 还是磁盘上那份配置，插件的 `llm_configure` 还没跑。
- `ask()` 返回 `ok=true / phase=streaming`，但从头到尾没有一次 HTTP 请求落地。
- `phase` 一直 `streaming`、`last_error` 空，直到子代理自己的 20 秒预算用尽被宿主判超时。

## 3. 两个真 bug

### 3.1 握手没有独立超时，一次不存在的端点吃掉整段预算

`LlmStream` 只有请求级 deadline（`timeout_sec`，正式配置里常是 120 秒）。一个已关闭/被丢弃的端口会让连接阶段一直等下去，直到**整个请求**的 deadline 到期；当调用方的预算（子代理 20 秒）比它短时，调用方先死，而且错误只说"超时"，不说端点不通。

修法：握手阶段单独一个预算（`kConnectTimeoutSec = 8.0`，取 `MIN(timeout_sec, 8.0)`），到点 `_fail("Connection timed out: ...")`，让重试在调用方预算内有机会发生。

### 3.2 改路由不传播给已经在跑的子代理

`AgentHost::llm_configure()` 把新配置推给 `llm_agents` 里的每个会话，但 `subagents` 里的子代理各持一份 `LlmConfig` 副本，没人管。真实场景就是"用户改了 provider 地址，正在跑的成员继续打旧地址"。

修法：同一个循环末尾把配置也推给每个 live child，并把该 child 的 `max_steps`（属于派工，不属于路由）还原回去。

两处合起来，phase 2 的时序变成：旧端点握手 8 秒失败 → 重试时用的已是新端点 → 1.2 秒完成 → 6 项全 done。

## 4. 探针自己的两处假红

### 4.1 g165 的 UI 断言写死了一个不存在的字符串

```gdscript
_check(status_label.text.contains("历史 6 项"), "phase2_ui_history", ...)
```

面板文案是 `已派出 %d · 运行 %d · 排队 %d · %s %d 项 · 自动续跑%s`，完成态的 `%s` 是"历史记录"、进行态是"任务"。所以实际文本是 `… · 历史记录 6 项 · …`，"历史 6 项"从来不会出现——这条断言无论队列多正确都是红的。

同时面板重绘有自己的节流，最后一项刚 done 的那一帧读到的还是上一帧的计数。改成"轮询到出现完成态文案为止（最多 3 秒）"，判据仍是"六项都完成"，只是不再要求它瞬时完成。

### 4.2 g150 的 mock 只看最后一条 user

`parent_llm_text` 红，`assistant_text` 是 `unexpected_prompt`。打点看到第 17 次请求的 user 是：

```
（系统）工具已关闭，本次任务到此为止，不要再写下一步计划。请现在按当前界面语言给用户写最终答复……
```

步数预算用尽时框架会追加这条 wrap-up user 消息（`llm_agent.cpp` 里的 `wrap_up`），于是"最后一条 user"不再是任务。mock 的 `decide()` 一直用 `_last_user()` 路由，收尾轮必然掉进 `unexpected_prompt`——也就是说这条断言在"成员恰好两步做完"时绿、慢一点就红，是假红。

修法：`_task_marker()` 倒序找**含 `G150_*` 标记的 user 消息**，跨过框架插入的收尾指令再路由。改完 g150 从 27 秒红变成 15 秒绿。

## 5. 证据

```
g165_team_queue   PASS 23.3s（phase1 26 项 + phase2 28 项）
g150_subagents    PASS 15.4s
g164_persistent_team PASS 27.4s   g167_team_writes PASS 33.9s
g269_team_task    PASS 20.0s      g270_team_edge PASS 23.1s
g271_nested_edge  PASS 32.1s      g275_file_sync PASS 13.3s
g281_workspace_write PASS 7.8s    g286_fs_fence PASS 24.8s
g292_changes_tools PASS 11.6s     g304_agent_scene_nodes PASS 104.6s
g95_resource_save_compress PASS 13.6s   g126_plan_repair PASS 19.4s
tools/check.py OK（173 工具 / 25 岗 / 13 playbook / 277 py）
```

## 6. 仍然开着的

- `g296_team_game`：结论仍是"派工时没授权写"（见 311），本轮没动。
- `g81_export_agent`：模板不编 agent 模块，架构缺口未动（见 310）。
- `g73_chat`、`g273_visual_execution`：既有红，本轮未触碰。