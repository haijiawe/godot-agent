# G218：工作台操作闭环与编辑器撤销

## 结论

G218 补齐工作台上一轮列出的六个实质缺口：Agent 文件写入进入编辑器 `UndoRedo` 事务；成员支持暂停/继续/详情；队列行支持右键上移/下移/取消；队列与活动时间每秒刷新；审批偏好弹窗真实打开并校正为 `400×260`；真实模型网关跑通六条编辑器任务，但带间歇性退出问题，见验证表。

G211 增至 58 项 PASS，G166 增至 102 项 PASS，G6 PASS，G72 PASS。`real_model_e2e.py` 有完整 `REAL_FAILURES=0` 记录，但同配置复跑两次在工具成功后、下一请求开始时以 `exit=-1` 中止，暂不能算稳定通过。`exit=-1` 已定位为测试进程之外以 `Stop-Process`/`.NET Process.Kill()` 触发的终止，包装器只透传该退出码；测试已改用唯一硬链接名并只对超时杀树，见 [227-g219-real-model-e2e-kill.md](227-g219-real-model-e2e-kill.md)。

## 文件写入接入编辑器撤销栈

`LlmAgent::_capture_written_state()` 在每次成功写工具后创建 `EditorUndoRedoManager` action，名称为 `智能体写入：<tool>`：

- do 方法把 after 文本写回文件；undo 方法把 before 文本写回或删除 Agent 新建文件。
- before 优先取同一文件上一次 `resource_after`，否则取 `resource_baselines`，因此同一文件连续写入每一步都有独立的 before/after。
- `commit_action(false)`：工具已经落盘，提交时不再重复执行 do。
- `AgentHost::apply_file_state_for_undo(path, exists, text)` 是 UndoRedo 回调，负责文本写回与删除新建文件。
- 只覆盖文本文件；二进制资源仍只保留原有文件级基线。

G72 在批准写入后实际调用 `EditorInterface.get_editor_undo_redo().get_history_undo_redo(0).undo()`，断言文件被删除，再 `redo()` 断言内容恢复。

## 成员与队列操作

成员：

- `LlmAgent` 新增 `pause()` / `resume()` / `is_paused()`。暂停发生在安全边界：当前流式响应与工具轮结束后不再启动下一请求；不会假装中断在途 HTTP。
- `AgentHost` 新增 `llm_subagent_pause()` / `llm_subagent_resume()`；`pausing`/`paused` 不再 poll、不再超时；继续时把暂停时长补回 `started_ms`。
- 成员行：`WorkbenchMemberDetail1..8`、`WorkbenchMemberPause1..8`、`WorkbenchMemberResume1..8`、`WorkbenchMemberStop1..8`；状态支持 `暂停中` / `已暂停`。

队列：

- `AgentHost::llm_team_queue_move(chat_id, task_id, delta)` 只在 `queued` 任务之间交换顺序，跳过运行/完成记录并保存团队状态。
- 队列行左键仍打开 JSON 详情；右键打开 `WorkbenchQueueMenu`（查看详情 / 上移 / 下移 / 取消任务），兼容 G211 既有左键断言。

## 时间与审批偏好弹窗

- `AgentDock` 每秒检查工作台是否可见，只更新已有 `WorkbenchQueueTimeN` / `WorkbenchActivityTimeN` 文本，不重建行、不抢焦点。
- 时间格式改为设计稿的 `mm:ss`（超过一小时 `h:mm:ss`）。
- `PreferencePopup` 设置 `wrap_controls=false`。否则首次 `popup_centered(400×260)` 会被隐藏态内容缓存的 820 px 高度钳住；G166 现在会真实打开弹窗并断言 `400×260` 与正文宽度。

## 验证

| 项 | 结果 |
|---|---|
| 构建 | `scons platform=windows target=editor accesskit=no d3d12=no module_agenthost_enabled=no module_agent_enabled=yes -j6` 成功 |
| G211 | `G211_CHECKS=58`；新增 `queue_time_refreshes`、`queue_menu_opens`、`queue_move_up/down`、`queue_cancel_removed`、`member_pause_action`、`member_paused`、`member_resume_action`、`member_resumed`、`paused_shot_saved` |
| G166 | `G166_CHECKS=102`；新增 `g218_preference_popup_visible/sized/body` |
| G6 | `G6_RESULT=PASS` |
| G72 | `G72_RESULT=PASS`；新增 `approve_editor_undo_available/named/removed/redo_restored` |
| 真实模型 | 有完整通过记录：`REAL_FAILURES=0`、`REAL_RESULT=PASS`，六条任务 `read / search / query / create / rotate / long_horizon`。同配置复跑两次出现 `exit=-1`：一次在 `long_horizon` 请求发出后，一次在 `workspace.search` 成功、`search_needle` 下一请求开始时；两次都没有引擎错误行，未定位，不能算稳定通过 |

截图：

- `docs/evidence/g218/workbench.png`
- `docs/evidence/g218/workbench-team.png`
- `docs/evidence/g218/workbench-paused.png`
- `docs/evidence/g218/chat.png`
- `docs/evidence/g218/preference.png`
- `docs/evidence/g218/approval.png`

## 边界

- G211 用本地确定性 SSE 端点每 250 ms 回一个 `workspace_read` 工具调用；探针在流式步骤中点“暂停”，等安全边界变为 `已暂停`，再点“继续”确认子代理回到 `running`，最后停止。暂停态截图 `docs/evidence/g218/workbench-paused.png` 显示 `已暂停 / 详情 / 继续 / 停止`、header `1 名成员已暂停`、footer `运行 0 · 暂停 1 · 排队 12`。
- 真实模型六条任务覆盖编辑器工具链，不覆盖新工作台按钮；工作台按钮由 G211 确定性夹具验收。
- 撤销只覆盖文本文件；二进制资源、撤销后已打开脚本编辑器的缓存刷新未纳入。
- 队列操作是左键详情、右键菜单；如果用户期望单击直接出菜单，需要再改交互。
