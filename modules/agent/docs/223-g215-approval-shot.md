# G215：真实审批卡截屏

## 结论

G215 解决 G72 散步时“状态机 PASS、截图却是空欢迎页”的问题：G72 探针改走真实 `ChatInput` / `ChatSend` 发送审批请求，并新增 `AgentDock::refresh(snapshot)` 的 GDScript 绑定，在等待审批后用当前快照强制重绘。`docs/evidence/g215/approval.png` 现在能看到固定琥珀色审批卡。

## 根因

G72 之前用 `host.llm_ask("approve write")` 直接驱动 AgentHost，状态机进入 `waiting_approval`，但 `AgentDock` 没有收到对应的刷新信号。探针截图时 dock 仍是发送前的欢迎页，所以底部显示 `空闲 · 第 0 步`。

把审批请求改为真实 UI 路径后，`ChatInput` 文本与 `ChatSend.pressed` 已能触发 `_send_chat()`，但 `_send_chat()` 只调用 `host->llm_ask()`，并不在返回后立即 `_render_chat()`。正常用户输入依赖 AgentHost 的下一帧刷新；探针在等待审批后立刻截图，错过了重绘窗口。

## 修复

- `AgentDock::_bind_methods()` 增加：

  ```cpp
  ClassDB::bind_method(D_METHOD("refresh", "snapshot"), &AgentDock::refresh);
  ```

  这是只读渲染入口，不改变 Host 状态，供测试探针和后续编辑器内脚本在外部状态变化后主动重绘。
- G72 探针新增 `_find_by_class()`，按运行时类名找到 `AgentDock`，在 `_wait_for_phase("waiting_approval")` 返回后调用 `dock.refresh(host.get_snapshot())`，再等 4 帧截图。
- 第一次审批从 `host.llm_ask()` 改为填写 `ChatInput` 并按 `ChatSend`，同时断言 `approve_ui_present`。
- G72 驱动在 `--shot` 时不再加 `--headless`，超时时把已捕获的部分日志写入文件，避免只看到一行 `timed out`。

## 验证

```powershell
python tests\g72_approval.py --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe --shot E:\GitHub\我的项目\godot-agent-v2-wt\docs\evidence\g215\approval.png
```

输出 `G72_RESULT=PASS`。截图 `docs/evidence/g215/approval.png` 1920×991，右侧可见：

```text
待批准：workspace.apply_patch
{"patch":"diff --git a/g72_approved.txt ...
批准有效期 80 秒；超时自动拒绝，工具不会执行
[允许] [拒绝] [总是允许] [总是拒绝]
```

底部状态条同时显示 `等待批准 · 第 0 步 · 工具 1 次 · 词元 30/5`。

## 边界

- `refresh` 只是渲染入口，不负责启动/恢复 LLM 轮次；调用方必须自己保证 snapshot 与当前 chat 一致。
- 截图里的审批卡仍复用 `ApprovalCard` 固定位置，没有新做动画。
- G72 的 `--shot` 模式依赖真实窗口；headless 仍只验证状态机，不验证像素。
