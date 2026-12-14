# 307 · 探针全量基线（2026-12-14）

第一份完整的探针基线。跑法：`python tests/run_all.py -j 1 --timeout 150 --record-timings`，单进程顺序执行，每个探针独立临时 `APPDATA`。耗时约 85 分钟。

## 结果

**153 / 250 通过，97 条红。**

按失败形态分：

| 形态 | 条数 | 说明 |
| --- | --- | --- |
| 断言失败 | 73 | 探针跑完、判定不过 |
| 超时 | 10 | 150 s 内没有返回，被 runner 杀进程树 |
| 外部桥断连 | 3 | `external bridge closed the connection` |
| 驱动异常 | 5 | 探针自己抛异常（Traceback） |
| 探针门禁 | 4 | `did not pass` / `missing <check>` |
| 其他 | 2 | |

按根因粗分（启发式，见下方说明）：

| 根因 | 条数 |
| --- | --- |
| 写死工具数/名单 | 35 |
| 需要真实模型（未配置） | 3 |
| 需要窗口（headless 无渲染） | 1 |
| 其余待逐个确认 | 58 |

## 已定位的根因

**1. 工具面增长后写死的计数与名单（最大一类）**

- `g3_smoke`：`editor_read_tool_count` / `editor_write_tool_count` / `editor_danger_tool_count` 三项全挂，其余通过。
- `g1_smoke`：82 项里唯一失败的是 `default_capability_count`。
- `g150_subagents`：`child tool list is not admin's read-only subset: child=10 admin=56`——管理员侧工具集长大了，子代理的白名单没跟着。
- `g163_work_modes`：工作模式的工具清单是字面量，与当前政策表不一致。

这和上一轮修掉的 `c6`（23/42/53）与 `g168`（10/24/50）是同一种病：断言记录的是写探针那天的工具面，而工具面从 39 长到了 173。**这类红不是功能坏了，是断言过时了**，修法是换成结构断言（子集关系、非空、每条都在对应层），不是把数字改成今天的值。

**2. 需要窗口的探针在无头环境必然红**

`g303_editor_visibility`：`headless has no render output; run the editor with a window`。它要验证“agent 的写入在编辑器里看得见”，无头下没有渲染输出，属于环境不满足，应当判 SKIP 而不是 FAIL。

**3. 需要真实模型的探针在未配模型时判红**

`g236_playtest_model`、`g236_real_image`、`g236_real_media`：`model is configured {'configured': False}`。这些是“真模型验收”，没有配置时就该跳过。同类还有 `g288_real_canvas` / `g289_real_canvas` / `g404m_skills_model`，本轮它们的失败原因还要单独看。

**4. 十个卡死**

`g101_autoplay`、`g101_playthrough`、`g320_chat_chrome` 等 10 个探针在 150 s 内不返回。runner 现在会杀掉整棵进程树，但探针自身没有超时仍是个缺陷——真要用在 CI 上会一直挂着。

## 需要单独查的（不能归到上面三类）

`g279_chat_recovery`（`messages '2' != 0`）、`g289_canvas`（43 通过 1 失败）、`g292_changes_tools`（15 通过 1 失败）、`g293_step_budget`（45 通过 2 失败）、`g293_import_dir`（8 通过 1 失败）、`g291_agent_game` / `g296_team_game`（`VERIFY=FAIL`）、`g267_gdextension_build`、`g298_soak`、`g46_blend_tree`、`g64_fourteen_capabilities`、`g65_unified_object`、`g80_network`、`g81_export_agent`、`g88_engine_surface`、`g91_multimesh`、`g92_scene_duplicate`、`g93_curve_signal`、`g97_editor_rotate_scale_drag`。

这些是“接近通过、只差一两项”，最可能是真回归，优先级应排在改断言之上。

## 探针会弄脏工作区

跑一轮之后 `git status` 里出现了 `docs/evidence/g173/*.png` 被改写、`tests/fixtures/g101-project/.agent/project_id` 与 `tests/fixtures/g76-project/icon.svg.import` 被新建。说明部分探针把产物直接写进仓库树，且写进 fixture 目录会污染后续运行。这一条要并进隔离工作（用户目录隔离只解决了 `user://`，没管仓库内写入）。

## 下一步

1. 先修“接近通过”的那 18 个——它们最可能是真回归。
2. 35 个写死计数的改结构断言，一次做完。
3. 需要模型/窗口的改成显式 SKIP，runner 汇总里单列 `SKIP=n`。
4. 10 个卡死的逐个加内部超时或隔离。
5. `tests/timings.json` 已由本轮生成，`--fast` 现在按实测时长选，不再是空档。

## 附：完整红名单

超时：`g101_autoplay` `g101_playthrough` `g101_export`? `g316_chat_live` `g317_chat_tools` `g318_chat_editor_receipt` `g319_chat_think` `g320_chat_chrome` `g321_retry` `g322_retry2` `g324_chat_polish` `g325_chat_table` `g326_chat_nav` `g327_chat_queue` `g328_verbose`

断言：`g0_smoke` `g100_playthrough` `g100_vertical_slice` `g10_task_verify` `g115_multi_client` `g121_external_tls` `g123_external_quota` `g126_plan_repair` `g127_retry` `g130_image_preview` `g132_tool_retry` `g133_resources` `g140_preview_cache` `g145_llm_cache` `g146_external_policies` `g148_team_policy` `g150_subagents` `g163_work_modes` `g164_persistent_team` `g165_team_queue` `g167_team_writes` `g168_chat_context` `g173_chat_model_picker` `g179_artifact_drop` `g1_smoke` `g201_tool_group` `g211_workbench_data` `g236_llm` `g269_team_task` `g271_nested_edge` `g273_visual_execution` `g274_visual_persistence` `g279_chat_recovery` `g289_canvas` `g291_agent_game` `g292_changes_tools` `g293_import_dir` `g293_step_budget` `g296_team_game` `g304_agent_scene_nodes` `g314_ecology` `g315_chat_ui` `g318_chat_editor_receipt` `g3_smoke` `g60_editor_additive_select` `g64_fourteen_capabilities` `g65_unified_object` `g72_approval` `g73_chat` `g74_plan` `g75_cards` `g76_tools` `g7_external` `g80_network` `g81_export_agent` `g88_engine_surface` `g8_editor_task` `g91_multimesh` `g92_scene_duplicate` `g93_curve_signal` `g97_editor_rotate_scale_drag` `g99_llm_vision` `g9_task_loop`