# G147 审批超时自动拒绝

状态：已完成（2026-12-04）。真实引擎 G72 48/0，构建 0 错误，G5/G6/G7 回归通过。

## 问题

G72 的写工具会在 `confirmation_required` 后进入 `waiting_approval`，并返回一个
`expires_in_ms=60000` 提示。这个值此前只是给 UI 看的字段：`LlmAgent` 不记录截止时间，
`poll()` 在等待审批时直接返回，`approve()` 只检查阶段和索引。结果是会话可以无限期停在
等待审批，几天后仍能批准一个本该过期的工具调用；Workbench 也没有任何有效期提示。

## 行为

- `LlmConfig` 新增 `approval_timeout_ms`，默认 `60000`，范围 `0..3600000`。
  `0` 表示沿用工具返回的 `expires_in_ms`；默认值把无上限等待收敛成 60 秒。
- 进入 `waiting_approval` 时记录单调时钟截止点：
  `deadline = now + MIN(工具 expires_in_ms, 配置 approval_timeout_ms)`。
  实际窗口写入 `pending_approval.expires_in_ms` 和 `pending_approval.timeout_ms`。
- `poll()` 在 `waiting_approval` 阶段检查截止点。过期后自动拒绝当前工具调用：
  - 写入 `approvals[]`：`approved=false`、`expired=true`、`reason="approval expired after N ms"`；
  - 追加 `code=approval_expired` 的 tool message，模型能看到调用被拒绝而不是成功；
  - `approval_expired_count++`，`last_error` 写入过期原因；
  - 继续执行同一批后续工具，或进入下一次模型请求。
- `approve()` 在用户签字前再查一次截止点。若已过期，不执行工具，返回
  `code=approval_expired` 并完成同样的自动拒绝收尾。自动过期已经收尾后再调用
  `approve()` 返回 `precondition_failed`（此时没有待批准调用）。
- `llm_state()` 新增配置上限 `approval_timeout_ms`、累计 `approval_expired_count`；
  `pending_approval` 新增静态 `timeout_ms` / `deadline_ms`。不暴露每帧变化的剩余毫秒，
  避免 Workbench 的 state 签名每帧重建。
- `llm_pending_approvals()` 的 `expires_in_ms` 现在等于实际窗口（已被配置上限裁剪）。
- Workbench：
  - 批准区文案追加“批准有效期 N 秒；超时自动拒绝，工具不会执行”；
  - 跨会话审批收件箱的 tooltip 显示有效期，底部状态说明超时自动拒绝；
  - 审批历史卡把 `expired=true` 映射为 `expired`，红色卡片显示“批准已过期，工具未执行”；
  - `chat_presentation.cpp` 把 tool message 的 `approval_expired` 映射为 `expired`。

## 边界

- 只处理“仍在等待审批”的调用。已经批准、拒绝或取消的调用不受影响。
- 过期不会回滚同一轮里更早执行的工具副作用，也不会撤销已写入文件的内容；它只阻止
  当前待批准工具执行。
- 截止点是进程内单调时钟，不持久化。进程重启后不会恢复等待中的审批，因此不存在
  “重启后继续倒计时”的语义。
- `approval_timeout_ms` 是上限，不是延长值：工具自身 hint 更短时按 hint。
- Workbench 不新增超时输入框，也不把该值写进 `EditorSettings`；默认 60 秒，外部编排
  通过 `llm_configure` 调整。这样避免在 UI 里再维护一份策略状态。
- 自动过期后 `approve()` 返回 `precondition_failed`，因为待批准项已经被 `poll()` 收尾；
  这是幂等安全行为，不会二次执行工具。

## 验证

- `tests/g72_approval.py` 新增 `expire write` 场景：配置 `approval_timeout_ms=1500`，
  mock 返回 `workspace_apply_patch`，等待 `waiting_approval` 后不再操作，断言：
  `expire_pending_timeout`、`expire_inbox_timeout`、`expire_no_write_before`、`expire_done`、`expire_no_file`、
  `expire_text=expired_ok`、`expire_count>=1`、`expire_error`、`expire_tool_closed`、
  `expire_history`、`expire_card`、`expire_late_approve`、`expire_late_no_file`。
  最终 `G72_FAILURES=0`、`G72_RESULT=PASS`，48 条 PASS。
- 回归：G5、G6、G7 全部 PASS；G7 仍产出 `G77_MODEL_ROUTING=PASS`、
  `G77_BUDGET_POLICY=PASS`、`G7_EXTERNAL=PASS`。
- 构建：`BUILD_EXIT=0`，`Time elapsed: 00:01:27.35`，参数含
  `module_agenthost_enabled=no`。
- 静态检查：`tools/check.py` 为 `117 tools / 12 capabilities / 150 Python files`，OK。

## 证据

- `docs/evidence/g147/README.md`
- `docs/evidence/g147/g72.txt`
- `docs/evidence/g147/g72-inner.txt`
- `docs/evidence/g147/g5.txt`
- `docs/evidence/g147/g6.txt`
- `docs/evidence/g147/g7.txt`
- `docs/evidence/g147/build.txt`
- `docs/evidence/g147/check.txt`

