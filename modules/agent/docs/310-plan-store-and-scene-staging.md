# 310 · 计划修复轮与场景暂存：两个真 bug 和一次口径修正

## 1. 计划修复轮终于跑起来了：g126 从 9 红到全绿

### 现象

`g126_plan_repair` 的 repair 段九项红：`repair_plan_done` `repair_round` `repair_nudges` `repair_verify_prompt` `repair_step_attempts` `repair_first_error` `repair_step_done` `repair_file_exists` `repair_file_content`。plan store 里 `steps[0].attempts` 恒为 0、`state` 恒为 `pending`、`last_tool` 恒为 `{}`，`PlanRunner::observe()` 因此永远看不到 `repairing`。

### 排查

先逐条核对过产品侧，确认不是产品问题：

- `TaskStore::record_tool_result()` 的 step 匹配用 `passes = {running, pending, failed}` + `_step_args_match()`，空 `match` 视为全匹配；`current_task[session_id]` 写入点（`plan()`）与读取点（工具执行时）是同一个 session。
- `TaskStore::verify()` 对空 acceptance + 空 results 走 `passed_count == size` → `"done"`，这条路径是通的。
- `_finalize_tool_call()` 传给 `record_tool_result()` 的是规范工具名 `workspace.apply_patch`，与 `task.plan` 存的完全一致。

真正的问题在**探针自己**：mock 用「transcript 里能不能找到 patch 目标文件名 + `"ok":true`」判断阶段，而 `task.plan` 的回包（`ok:true`，且 `steps[].intent` 里就写着目标文件名）让这个判据在第 3 次请求时立刻成立，于是 mock 跳过「先失败一次」，直接去 `task_verify`，plan 永远停在 `planning`。后来改成「nudge 文本」判据后又暴露第二层：`PlanRunner` 会把失败尝试从 transcript 里回退掉，只留一条 nudge，因此 `tool_count` 会在 1 和 0 之间反复，mock 于是反复重建 plan。

### 判据

nudge 是可靠信号，而且它确实是 **请求的尾条 system 消息**（不是内部状态）：三次真实抓取分别看到

```
One or more plan steps failed. ... Repair round 1/2.
All plan steps are done. Call task.verify with evidence_call_ids ...
The plan is complete. Summarize what changed and cite the verification evidence.
```

### 修法

`tests/g126_plan_repair.py`：

- 新增模块级 `MOCK_STATE`，`_run_mode()` 每次启动编辑器前清空，用 `repair_planned` / `repair_fixed` / `budget_planned` / `budget_read` 记阶段，不再依赖会被回退的 tool 行。
- repair 决策改为：`The plan is complete` → 收尾文本；`All plan steps are done` → `task.verify`；`Repair round` → 补丁（已补过则直接 verify）；否则「第一次建 plan，之后发坏补丁」。
- budget 决策改为：`All plan steps are done` → verify；`Repair round 1/` → 再读一次；`Repair round 2/` → 再 verify；其余先 plan 再 read。
- `_plan_repair()` 的 step `intent` 去掉目标文件名，避免 plan 回包再被当成 patch 结果。

`tests/fixtures/g126-project/addons/g126_probe/plugin.gd`：`budget_tool_calls` 从 5 改成 6，并在断言上方写清理由——`max_repair_rounds=2` 允许两轮修复，所以预算是**第三次** verify 失败时才耗尽：`plan + read + 三次 verify + 两次 verify 之间的一次 read = 6`。这条断言的目的只有一个：循环必须终止，不是死循环。原值 5 与「允许两轮修复」的语义自相矛盾，且该探针从未绿过，属于断言写错而非产品退化。

### 证据

```
G126_PLAN_REPAIR=PASS
G126_PLAN_BUDGET=PASS
G126_PLAN_BATCH=PASS
G126_RESULT=PASS
```

## 2. 真 bug：内嵌子资源被编辑后，`scene.save` 永远绕过暂存与审阅

### 现象

g126 的 batch 段（也就是 g273 场景暂存那套断言）六项红：`scene_stage_review_staged` `scene_stage_review_diff` `scene_stage_review_marker` `scene_stage_applied` `scene_stage_editor_clean` `scene_stage_disk_absent`。回包里有 `kind=scene` 的写记录，但 `staged` 缺失、`diff_available=false`，`llm_keep_writes()` 拿到 `{"applied":0,"files":[]}`，而磁盘上场景已经被改。

### 定位

`scene/scene_save.cpp` 走暂存分支的条件里有一条 `!_has_edited_external_resources()`。临时打点后拿到：

```
G231_STAGE_CHECK stage=true sid=s1 same=true preview=false tscn=true exists=true edited=true
G231_EDITED_RESOURCE path=res://main.tscn::SphereMesh_agent class=SphereMesh
```

被判成「外部资源」的其实是**当前场景自己的内嵌子资源**：`scene.mutate` 新建的 `SphereMesh` 被 `ResourceCache` 缓存、路径带 `::` 后缀、`is_edited()` 为真。于是这个守卫在任何一次「在场景里新建/改子资源」之后就锁死，`scene.save` 退回直接写盘，暂存层、diff、`changes.keep` 审阅链全部失效。这不是偶发环境问题：只要模型用 `scene.mutate` 加过一个网格/材质，整条审阅链就废了。

### 修法

`_has_edited_external_resources()` 跳过带 `::` 的子资源路径——子资源随宿主文件一起保存，不需要单独落盘，也不该拦住场景暂存：

```cpp
// Sub-resources carry a "::" suffix and are saved together with the file
// that owns them, so a locally edited mesh/material must not force the
// save down the direct editor path.
if (path.contains("::")) {
    continue;
}
```

真正的独立资源（`.tres`/`.res` 被编辑）仍然走直接路径，守卫的原始意图不变。

### 证据

- g126 三模式全绿（含 batch / g273 段）。
- 回归：`g126_plan_repair` `g275_file_sync` `g281_workspace_write` `g286_fs_fence` `g292_changes_tools` `g304_agent_scene_nodes` `g95_resource_save_compress` → `RUN_SUMMARY=7/7 failed=0 skipped=0`。

## 3. 仍然开着的

- `g273_visual_execution`：`visual_stage`（UI 节点 `ExecutionStage` 在 headless 下找不到/不可见）红。已用 `git stash` 掉 `scene_save.cpp` 重新编译对照，一样红，**既有红**，与本轮无关。
- `g296_team_game`：本机模型中转可达，团队子代理 4–5 步就 `done`、`breakout/` 空产出。当前假设是子代理工具面（常驻 router 面 + `tool_search`）不直接包含父代理授权的写工具，小模型想不起来先 `tool_search`。未定论。
- `g81_export_agent`：本轮按计划重建了 `target=template_debug`（`scons` 25s 成功），但二进制里 `AGENT_EXTERNAL_LISTENING` / `AgentHost` / `playtest_state` 计数均为 0。根因不是「旧产物」，而是 `modules/agent/config.py` 的 `can_build()` 返回 `env.editor_build`——**模板构建根本不编 agent 模块**。这与 `agent_host.cpp` 里「同一个 localhost 桥接同时服务编辑器和导出的游戏」的设计意图直接矛盾，属于架构缺口：要把运行时桥接从编辑器依赖里拆出来才能进模板。本轮不动，先记为待办。
- `g73_chat`：`editor phase one exited 2`，已 stash 对照验证为既有环境问题。