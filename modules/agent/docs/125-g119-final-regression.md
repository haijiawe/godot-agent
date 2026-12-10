# G119 收尾回归与剩余边界

> 状态：**G119 完成；真实模型 e2e 已跑通**。本文件只记录本轮实际跑过的命令与结果，不把未跑项写成通过。

## 1. 构建与静态检查

```powershell
# 构建树
Set-Location -LiteralPath 'D:\godot-master\godot-master'
$env:PYTHONPATH="$env:TEMP\scons_pkg"
& 'D:\Dev\Python315\python.exe' -c "import sys; from SCons.Script import main; sys.exit(main())" `
  platform=windows target=editor accesskit=no d3d12=no `
  module_agenthost_enabled=no module_agent_enabled=yes -j6
# EXIT=0

python tools/check.py
# 117 tools, 12 capabilities
# 129 Python files（G119 当时；G124 后为 132，G125 后为 133，G126 后为 134，G127 后为 135，G128 后为 136，G129 后为 137，G130 后为 138，G131 后为 139，G132 后为 140，G133 后为 141，G134 后为 141，G135 后为 142）
# checks: OK
```

构建期间修掉的真实编译/运行问题：

- `llm_state_chat() const` 调用非 const `_llm_for_chat(id, false)` → 改用已有的 const 重载。
- `ItemList::get_selected_items()` 返回 `Vector<int>`，不是 `Array`。
- `chat_store_tool_preferences` 没有绑定到 GDScript → 补绑定；偏好写入递增 revision，Workbench 30 帧刷新能看到。
- `task.plan` 传不存在的 `task_id` 会返回 `not_found`，测试改为省略 `task_id`。
- 计划/活动定位在隐藏 Tab 上同步 `scroll_to_line`，scroll bar 仍是 0 → 改 `call_deferred` 后布局完再滚。
- 批量拒绝状态栏原先读 `approved`，拒绝时永远显示 0 → `llm_approve_all` 增 `rejected` 计数，状态栏按实际拒绝数显示；G73 的 `batch_reject_all` 覆盖 `approved=0,rejected=count`。
- 断连后排队 `tools/call` 可能回退默认 session → 主线程执行前检查连接状态与授权；第一版把检查套到所有请求，G13 的裸 `tools/list` 客户端超时，缩到 `tools/call`/`tools/call_batch` 后 G13 14/0、G115 25/0 都恢复。

## 2. 回归结果

| 测试 | 结果 | 说明 |
|---|---|---|
| `tests/g6_workbench.py` | 65/0 | headless；偏好面板、计划定位、Activity 定位 |
| `tests/g6_workbench.py --headful` | 67/0 | 追加两条真实像素滚动 |
| `tests/g73_chat.py` | 77+17/0 | 批量审批、后台批准/取消、跨进程恢复 |
| `tests/g72_approval.py` | 30/0 | 单会话审批/偏好/持久化 |
| `tests/g7_external.py` | PASS | 标准外部桥 smoke；未带 session 的旧客户端仍可用 |
| `tests/g115_multi_client.py` | 25/0 | 每连接 session、跨连接拒绝、600/min 配额、断连释放 |
| `tests/g13_external_robust.py` | 14/0 | 多客户端、慢读背压、输出/入站上限 |
| `tests/g43_external_events.py` | 15/0 | 订阅、事件游标、日志通知 |

日志在 `docs/evidence/g116`、`g117`、`g118`、`g119`；本轮没有重跑与这三块无关的 G75/G7 全量，不能把历史结果当成新结果。

## 3. 真实模型 e2e：已跑通

网关恢复后补跑 `tests/real_model_e2e.py`，模型 `auto/deepseek-v4.1-flash`，OpenAI 兼容地址 `http://127.0.0.1:3425/v1`。密钥只放子进程环境变量，未写命令行、日志或仓库。

| 运行 | 结果 | 关键断言 |
|---|---|---|
| headless 六任务 | **27/0** | 读文件精确值、唯一标记搜索、场景树查询、创建节点并 live 查询后 undo、Box 旋转 30° 后 undo、长程双节点单次 mutation 后 undo |
| `--headful --vision` | **33/0** | 追加红 Box 截图；`vision_image_sent`、`vision_no_drop`、`vision_screenshot`、`vision_answer` 全过，模型回答 `Red` |

rotate 用例把 `max_steps` 临时压到 1，模型只发一次 gizmo 调用，`status=max_steps` 是预期的步预算终止；判据看 `phase=done`、旋转实际 30°、undo 恢复 0°。

日志：`docs/evidence/g119/real-model-headless.log`、`docs/evidence/g119/real-model-vision.log`。

## 4. 剩余边界（已全部补齐）

| 项 | 状态 | 说明 |
|---|---|---|
| 外部桥 TLS | 已完成（G121） | 可选服务端 TLS、证书校验、半配置 fail-closed，见 [127-g121-external-tls.md](127-g121-external-tls.md) |
| LLM 多线程 | 已完成（G122） | `LlmStream` worker 线程跑 HTTP/SSE，见 [128-g122-llm-thread.md](128-g122-llm-thread.md) |
| 持久化配额 | 已完成（G123） | 按 token hash 的固定窗口账本跨重启累计，见 [129-g123-persistent-quota.md](129-g123-persistent-quota.md) |
| mTLS/证书轮换 | 已完成（G124） | 客户端证书校验与不中断连接的证书热轮换，见 [130-g124-external-mtls.md](130-g124-external-mtls.md) |
| 配额账本崩溃一致性 | 已完成（G125） | `.tmp` + rename、启动恢复、损坏 fail-closed，见 [131-g125-quota-durability.md](131-g125-quota-durability.md) |
| 计划修复轮/预算停止 | 已完成（G126） | 失败重试、`repair_budget_exhausted` 停止、Workbench 停止卡/状态栏，见 [132-g126-plan-repair.md](132-g126-plan-repair.md) |
| 停止卡重试 | 已完成（G127） | 截断失败轮后重发最后一条 user，`llm_retry()` + `CardRetry`，见 [133-g127-message-retry.md](133-g127-message-retry.md) |
| Workbench 视觉开关 | 已完成（G128） | 设置里 `auto/always/never`，写 `EditorSettings` 并启动恢复，见 [134-g128-vision-switch.md](134-g128-vision-switch.md) |
| 上下文面板补全 | 已完成（G129） | 选中节点、当前/打开脚本、最近场景；打开面板即时刷新，见 [135-g129-context-panel.md](135-g129-context-panel.md) |
| 结果区截图预览 | 已完成（G130） | 工具卡缩略图、详情大图；`image_path` 只进 UI，见 [136-g130-image-preview.md](136-g130-image-preview.md) |
| 每步图片预算 | 已完成（G131） | 设置面板 `LLMMaxImages` 0–8，保存到 `llm_configure` 与 `EditorSettings`，见 [137-g131-image-budget.md](137-g131-image-budget.md) |
| 失败工具重试 | 已完成（G132） | `llm_retry_tool(call_id)` 替换旧结果后同参数重跑；工具卡与 `ui_command retry`，见 [138-g132-tool-retry.md](138-g132-tool-retry.md) |
| 按会话资源面板 | 已完成（G133） | 从 `tool_calls` 提取路径、`Resources` 页、文件系统定位、切会话刷新，见 [139-g133-resources-panel.md](139-g133-resources-panel.md) |
| 外部 UI 后台重试 | 已完成（G134） | `ui_command retry` 接受 `chat_id`，不切换 active 会话，见 [140-g134-background-retry.md](140-g134-background-retry.md) |
| 外部桥远程绑定 | 已完成（G135） | 非回环必须 16+ token + TLS，mTLS 可选，见 [141-g135-remote-bind-auth.md](141-g135-remote-bind-auth.md) |
| 工具能力降级 | 已完成（G136） | `tools=false` 时 LLM 请求不带工具 schema，见 [142-g136-tool-capability-gate.md](142-g136-tool-capability-gate.md) |
| 模型故障降级 | 已完成（G137） | 同 endpoint 备用模型，一次自动重试，见 [143-g137-model-fallback.md](143-g137-model-fallback.md) |
| 模型请求限流 | 已完成（G138） | 每会话每分钟请求上限，超限不发 HTTP，见 [144-g138-request-rate-limit.md](144-g138-request-rate-limit.md) |
| 资源面板扫工具结果 | 已完成（G139） | 工具结果 JSON 的路径也进 `Resources`，同调用去重与解析预算，见 [145-g139-resource-results.md](145-g139-resource-results.md) |
| 结果区缩略图缓存与像素上限 | 已完成（G140） | 预览按 `path + mtime + size` 缓存 24 条，超过 1024 像素缩放；卡片与详情共享，见 [146-g140-preview-cache.md](146-g140-preview-cache.md) |
| 每轮图片总预算 | 已完成（G141） | `max_images_per_turn` 0–64，跨步骤累计；超限入队丢弃、请求前修剪，设置持久化；见 [147-g141-image-turn-budget.md](147-g141-image-turn-budget.md) |
| 失败工具编辑参数重试 | 已完成（G142） | `override_args` 同步改写 assistant `tool_calls`；详情窗 JSON 编辑、`ui_command args`；见 [148-g142-tool-retry-args.md](148-g142-tool-retry-args.md) |
| 外部桥 per-client token 与吊销 | 已完成（G143） | clients 文件、`clientId`、`reload_external_clients` 实时吊销/轮换、`stats` 活跃客户端；见 [149-g143-external-clients.md](149-g143-external-clients.md) |
| 外部桥持久配额按客户端 | 已完成（G144） | 配额 key 优先 `client:` + id 哈希，legacy token/匿名不变；`quota_dimension`；见 [150-g144-per-client-quota.md](150-g144-per-client-quota.md) |
| 引擎内 LLM 响应缓存 | 已完成（G145） | 显式开启、完整请求体 SHA-256、TTL/LRU；无工具/无图片/无工具历史才缓存；命中不发 HTTP 但走正常完成路径；见 [151-g145-llm-cache.md](151-g145-llm-cache.md) |

> G120 已补上原“逐会话审批列表 UI”一项，见 [126-g120-approvals-inbox.md](126-g120-approvals-inbox.md)；G121 补上外部桥 TLS，见 [127-g121-external-tls.md](127-g121-external-tls.md)；G122/G123 补上 LLM 多线程与持久化配额，见 docs/128–129；G124 补上 mTLS/证书轮换，见 docs/130；G125 补上配额账本崩溃一致性，见 docs/131；G126 补上计划修复轮/预算停止，见 docs/132；G127 补上停止卡重试，见 docs/133；G128 补上 Workbench 视觉开关，见 docs/134；G129 补上上下文面板，见 docs/135；G130 补上结果区截图预览，见 docs/136；G131 补上每步图片预算，见 docs/137；G132 补上失败工具重试，见 docs/138；G133 补上按会话资源面板，见 docs/139；G134 补上外部 UI 后台会话重试，见 docs/140；G135 补上外部桥远程绑定鉴权门，见 docs/141；G136 补上工具能力降级，见 docs/142；G137 补上模型故障降级，见 docs/143；G138 补上每会话模型请求限流，见 docs/144；G139 补上资源面板扫描工具结果，见 docs/145；G145 补上引擎内 LLM 精确响应缓存，见 docs/151。
