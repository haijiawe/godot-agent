# G120 跨会话审批收件箱

> 状态：**完成**。补上 G119 记录的最后一项 Workbench 产品缺口：后台会话等待批准时，不再需要逐个切换会话才能发现。

## 1. 问题

G116 的批量审批行只显示“当前有几个会话在等”，行内最多列前 4 个标题；G118 让宿主支持按任意 `chat_id` 批准/取消，但 Workbench 仍没有独立入口。用户切到别的会话后，后台等待中的写调用只能靠轮询或切回原会话发现。

## 2. 实现

Workbench 新增 `Approvals` 页，位置在 `Chat` 与 `Tasks` 之间：

| 控件 | 作用 |
|---|---|
| `ApprovalsStatus` | 显示等待会话数；空态为“没有等待批准的调用。” |
| `ApprovalsList` | 每个等待会话一行：标题、工具、参数预览；metadata 存 `chat_id`，tooltip 带完整调用 id |
| `ApprovalsAllow` | 批准选中会话，**不切换** active chat |
| `ApprovalsReject` | 拒绝选中会话，**不切换** active chat |
| `ApprovalsOpen` | 切换到选中会话并回到 Chat 页，复用现有 `ApprovalRow` 继续逐次审批 |

数据源是 `AgentHost::llm_pending_approvals()`，批准/拒绝走 `llm_approve_chat(chat_id, ...)`。列表按 `chat_id` 恢复选择，避免刷新时把用户选中的行丢掉。`AgentDock::refresh()` 的主签名加入 pending 列表，因此后台会话从 `streaming` 进入 `waiting_approval` 时，即使当前会话状态没变也会重建收件箱。

没有新增工具、能力位或协议字段；这是纯 Workbench 宿主侧投影。

## 3. 验收

| 检查 | 结果 |
|---|---|
| 构建 `module_agent_enabled=yes` | EXIT=0 |
| `tools/check.py` | 117 tools / 12 capabilities / 129 Python files，OK |
| G6 headless | **67/0**（新增 `tabs_six`、收件箱控件与空态禁用断言） |
| G6 headful | **69/0**（含原两条真实像素滚动） |
| G73 阶段一 | **93/0**（新增 16 项收件箱断言） |
| G73 阶段二 | **17/0** |
| G9 | **43/0**（六个 Tab 名称更新） |

G73 的收件箱场景实际创建 3 个等待会话 + 1 个空闲会话：列表显示 3 行；在空闲会话为 active 时点“允许”，目标会话完成且 active 不变；点“拒绝”，另一会话完成且 active 不变；点“打开会话”，active 切到目标、Tab 回到 Chat，再用原 `ApprovalAllow` 完成。

日志：`docs/evidence/g120/`。

## 4. 仍未完成

- 外部桥 TLS 已由 G121 补，见 [127-g121-external-tls.md](127-g121-external-tls.md)。
- LLM 多线程（仍是主线程逐帧 `poll()`；G114 的并行是多状态机，不是多线程 HTTP）。
- 持久化配额（600/min 窗口在进程内，重启清零）。

这两项没有在本轮冒充完成。
