# G108：审批历史随会话持久化

## 目标

G105/G106 已经把审批卡片做进 Workbench 和外部 UI，但审批历史只存在
`LlmAgent::approvals` 内存数组里。关闭编辑器后，重启只能恢复消息，
`kind=approval` 卡片消失；切换到另一个会话再切回来，审批历史也会被
`load_messages()` 的 `_clear_state()` 清空。

G108 把审批历史变成 ChatStore 的一部分：

- 每个会话独立保存 `approvals`；
- 批准或拒绝后立刻写盘；
- 新建、切换、删除会话和重启后按会话恢复；
- 清空会话时同步清空审批历史；
- 旧 `version=1` 存档没有 `approvals` 字段时按空数组加载，不破坏兼容。

## 存储

`ChatStore::Chat` 新增：

```cpp
Array approvals;
```

`save()` 仍然写 `version=1`，每个 chat 多一个可选字段：

```json
{
  "id": "chat_1",
  "title": "…",
  "created": 0,
  "updated": 0,
  "message_count": 2,
  "approval_count": 1,
  "messages": [],
  "approvals": [
    {
      "tool": "workspace.apply_patch",
      "args": { "patch": "…" },
      "call_id": "call_1",
      "approved": false,
      "reason": "probe rejects",
      "at_ms": 123456,
      "at_unix_ms": 1760000000000
    }
  ]
}
```

清洗规则：

| 字段 | 规则 |
| --- | --- |
| 数组上限 | 每会话最多 50 条，超出丢弃最旧之后的尾部 |
| `tool` / `call_id` | 最多 120 字符 |
| `args` | 复用 `_compact_value()`：内联图片/二进制替换、深度 6、长文本 160000 字符截断 |
| `reason` | 最多 1000 字符 |
| `approved` | 强制布尔 |
| `at_ms` | 保留原值；它是进程 uptime，只用于同进程排序 |
| `at_unix_ms` | 新增，Unix epoch 毫秒；跨重启可解释的时间 |

`_chat_meta()` 增加 `approval_count`，会话列表不返回审批正文；
`_chat_public()` 才带完整 `approvals`，供 `active_chat()` 和存档使用。

## 读写路径

1. `LlmAgent::approve()` 生成记录后先 push 到 `approvals`，再调用
   `AgentHost::chat_store_approvals(approvals)` 写回当前会话；
   批准和拒绝两条路径都覆盖。
2. `LlmAgent::load_messages(messages, approvals)` 先 `_clear_state()`，
   再同时恢复消息和审批历史；默认参数保持旧调用兼容。
3. `AgentHost` 构造、`llm_select_chat`、`llm_delete_chat` 的活动会话切换
   都传 `chat_store.active_approvals()`。
4. `llm_new_chat` 仍用空审批数组；`llm_reset()` 经
   `chat_clear_messages()` 同时清空消息和审批。
5. `ChatStore::set_active_approvals()` 清洗、touch、save；
   `active_approvals()` 返回深拷贝，避免 UI 改到存档内存。

## 验证

构建：`module_agent` 增量编译 + editor 链接通过。

`tests/g73_chat.py` 扩为两进程审批持久化：

- Phase one 在 `persist me` 会话里切到 write 档，mock 返回
  `workspace_apply_patch`，确认进入 `waiting_approval`；
- `llm_approve(true)` 后完成，断言 `approvals.size()==1` 且 `approved=true`；
- 新建第二个会话、切回 `persist me`，断言审批记录仍在；
- Phase two 重新启动同一工程，`llm_select_chat(persist_id)` 后断言
  `restored_persist_approval`，证明跨进程恢复。

实际结果：

```text
G73 phase one: 28 G73_PASS, G73_FAILURES=0
G73 phase two: 16 G73_PASS, G73_FAILURES=0
G73_RESULT=PASS
```

回归：

```text
tools/check.py: 117 tools / 12 capabilities, 128 Python files, checks OK
G6: 48 G6_PASS, G6_FAILURES=0, G6_RESULT=PASS
G7: G7_EXTERNAL=PASS, G7_RESULT=PASS
G75: G75_RESULT=PASS
```

证据：

- `docs/evidence/g108/build.log`
- `docs/evidence/g108/check.txt`
- `docs/evidence/g108/g73-chat.log`
- `docs/evidence/g108/g73-phase-one.log`
- `docs/evidence/g108/g73-phase-two.log`
- `docs/evidence/g108/g6-probe.log`
- `docs/evidence/g108/g6-workbench.log`
- `docs/evidence/g108/g7-external.log`
- `docs/evidence/g108/g75-cards.log`

## 边界

- `pending_approval` 仍是进程内瞬态；重启后不会继续一个未完成的确认，
  只恢复已经批准/拒绝的历史。
- 审批偏好（按工具记忆“总是允许”）未做；每次写工具仍按权限门询问。
- 审批历史只在 ChatStore 和 `ui_state.llm.approvals` 暴露；Workbench
  仍用卡片展示，没有独立的审批历史面板。
- `at_ms` 是进程 uptime，跨重启不要用它排序；跨重启时间用
  `at_unix_ms`。
