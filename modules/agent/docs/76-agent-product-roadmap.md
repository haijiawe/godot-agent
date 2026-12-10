# Agent 产品路线图：前端、后端与 G72–G235 + G78R

> 这份文档解决“引擎工具很强，但 Agent 还不像一个完整产品”的问题。
> 它不重复 `docs/00-plan.md` 的引擎里程碑，而是从**用户一次任务**的完整链路
> 看前端、后端、Agent 内核还缺什么。
>
> 注：2026-12 实际落地的“G76”是**工具面补齐**（[82-g76-tool-completeness.md](82-g76-tool-completeness.md)），与本文件原计划的 G76“外部前端契约”不是同一件事；外部 UI 契约已由 G106 落地单客户端读/写面（[112-g106-external-ui-contract.md](112-g106-external-ui-contract.md)），G107 补统一只读指标 `agent/stats`（[113-g107-agent-stats.md](113-g107-agent-stats.md)），G108 补审批历史持久化（[114-g108-approval-persistence.md](114-g108-approval-persistence.md)），G109 补模型能力表（[115-g109-model-capabilities.md](115-g109-model-capabilities.md)），G110 把能力表接进 Workbench 设置（[116-g110-workbench-capabilities.md](116-g110-workbench-capabilities.md)）。G111–G145 继续补产品层：调用轨迹精确行定位（[117](117-g111-call-trace.md)）、按工具审批偏好（[118](118-g112-tool-preferences.md)）、逐轮 trace 与成本（[119](119-g113-turn-trace-cost.md)）、多会话并行（[120](120-g114-parallel-chats.md)）、多客户端外部桥（[121](121-g115-multi-client.md)）、批量审批/偏好面板/计划步精确行（[122](122-g116-workbench-batch-preferences.md)）、每连接会话隔离与工具调用配额（[123](123-g117-bridge-sessions-quota.md)）、后台会话审批/取消与真实像素滚动（[124](124-g118-background-approval-cancel.md)）、跨会话审批收件箱（[126](126-g120-approvals-inbox.md)）、外部桥 TLS（[127](127-g121-external-tls.md)）、LLM 网络线程（[128](128-g122-llm-thread.md)）、持久化配额（[129](129-g123-persistent-quota.md)）、mTLS 与证书热轮换（[130](130-g124-external-mtls.md)）、配额账本崩溃一致性（[131](131-g125-quota-durability.md)）、计划修复轮与预算停止（[132](132-g126-plan-repair.md)）、停止卡重试上一条 user（[133](133-g127-message-retry.md)）、Workbench 视觉开关（[134](134-g128-vision-switch.md)）、上下文面板补全（[135](135-g129-context-panel.md)）、结果区截图预览（[136](136-g130-image-preview.md)）、Workbench 每步图片预算（[137](137-g131-image-budget.md)）、失败工具调用重试（[138](138-g132-tool-retry.md)）、按会话资源面板（[139](139-g133-resources-panel.md)）、后台会话重试（[140](140-g134-background-retry.md)）、远程绑定鉴权门（[141](141-g135-remote-bind-auth.md)）、工具能力降级（[142](142-g136-tool-capability-gate.md)）、模型故障降级（[143](143-g137-model-fallback.md)）、每会话模型请求限流（[144](144-g138-request-rate-limit.md)）、资源面板扫工具结果（[145](145-g139-resource-results.md)）、结果区缩略图缓存与像素上限（[146](146-g140-preview-cache.md)）、每轮图片总预算（[147](147-g141-image-turn-budget.md)）、失败工具编辑参数重试（[148](148-g142-tool-retry-args.md)）、外部桥 per-client token 与实时吊销/轮换（[149](149-g143-external-clients.md)）、持久配额按客户端维度（[150](150-g144-per-client-quota.md)）、引擎内 LLM 精确响应缓存（[151](151-g145-llm-cache.md)）、外部桥 per-client 权限范围/配额上限/token 过期（[152](152-g146-external-policies.md)）。真实模型 e2e 已跑通（headless 27/0、headful+vision 33/0）；G235 用本机网关跑 400 个兄弟节点 + 12 层深链的大场景，31 checks/0 FAIL，见 [244-g235-real-model-bigscene.md](244-g235-real-model-bigscene.md)。

## 1. 结论

v2 的“手”已经够用：121 个高层工具、12 个能力位、场景/资源/动画/运行时/UI/工程/导出都有真机验收。
“脑”和“界面”还停在可演示阶段：

| 层 | 现在有什么 | 还缺什么 |
|---|---|---|
| 引擎工具 | 121 个工具、确认门、撤销、事件流 | 工具发现与组合足够，但缺少面向任务的工具推荐/裁剪 |
| 父/子代理 | G150 只读子任务：独立临时上下文、角色子集、`.read` 工具面与执行入口二次拦截、4 并发/16 记录/步数/超时/取消传播；G151 Workbench `Agents` 页；G152 父会话吸收子代理 token/USD 并在 spawn 时收紧子预算；G153 `agent.cancel` 与 timeout 覆盖；G233 递归一层：`orchestrator` 子代理可再派只读子代理，depth 2 停手，根会话可看/取消整棵树 | 递归只读、不接受写入授权；更深层团队预算仍是逐层吸收，不是原子池 |
| 职能角色 | G148 项目级 `allow/deny` 与默认拒绝；G149 多角色并集/deny 优先；G154 内置 `godot-team` 八角色（viewer/orchestrator/scene/script/resource/ui/qa/admin）与 `preset` 加载、同名覆盖/自定义追加；G234 角色可选 `rules`：按工具声明 `path_args` + `allow_paths/deny_paths`，deny 优先，执行入口硬拦截 | 规则只检查显式声明的路径参数；patch 正文、场景节点逻辑路径还不是一等路径参数 |
| LLM 循环 | 流式 SSE、工具循环、G73b 上下文构建与 token 预算、G74 计划-执行-验证、G126 修复轮/预算停止、G127 消息级重试、G128 视觉开关、G109 模型能力表（工具/视觉/上下文声明与 auto 视觉门控）、G113 逐轮 trace/成本、G114 多会话交错、G122 HTTP/SSE worker 线程 | 多模型降级、缓存、真实模型修复轮覆盖 |
| 人机协作 | G72 写工具暂停/批准/拒绝、权限切换；G75 批准历史卡片；G108 审批历史随会话持久化；G112 按工具 allow/deny 偏好；G116 批量批准/拒绝与偏好管理面板；G118 后台会话按 id 批准/取消；G147 审批超时自动拒绝；G148 项目级团队策略与角色工具白名单；G149 多角色会话（allow 并集、任意 deny 优先） | 无（人机协作路线图项已补齐） |
| Workbench | G105：会话重命名/删除/搜索、busy 文案一致、按钮聚焦、卡片详情与页级跳转；G108 审批历史随会话恢复；G110 设置面板展示模型能力表；G111 精确行定位；G114 多会话后台并行；G113 Activity 逐轮轨迹；G116 计划步骤精确行到像素；G118 真实窗口像素滚动断言；G129 上下文面板；G130 截图预览；G131 每步图片预算；G132 失败工具重试；G133 按会话资源面板；G139 资源面板扫工具结果；G140 缩略图缓存与 1024 像素上限；G141 每轮图片总预算；G142 失败工具编辑参数重试 | 无（Workbench 路线图项已补齐） |
| 外部入口 | NDJSON JSON-RPC、事件订阅、MCP；G106 `ui_state`/`ui_command` 单客户端契约，G107 `agent/stats` 轻量指标，G115 最多 8 客户端连接隔离；G117 每连接独立会话、工具调用配额（600/min）、断连释放；G121 可选 TLS；G123 持久化配额；G124 mTLS 与证书热轮换；G125 账本崩溃一致性；G135 远程 bind 鉴权门；G143 per-client token、`clientId`、实时吊销/轮换；G144 持久配额按客户端分桶 | 配额上限仍服务器级；无 token 过期/权限级别 |

**路线判断**：继续以**原生 C++ Workbench** 为主界面，不引入 WebView/Rust 控制面；
同时把 `AgentHost` 的 UI 读模型与命令做成稳定契约，未来需要独立前端时通过
NDJSON/JSON-RPC 接，不重写引擎侧。

## 2. 前端与后端的边界

```text
┌──────────────────────────── Workbench (C++ EditorDock) ───────────────────────────┐
│ Chat / Tasks / Problems / Diff / Activity / Settings                              │
│ 只读快照 + 命令：refresh(snapshot), llm_ask, llm_approve, set_host_tier, ...       │
└───────────────────────────────────┬───────────────────────────────────────────────┘
                                    │ 同进程调用（主线程）
┌───────────────────────────────────▼───────────────────────────────────────────────┐
│ AgentHost（引擎内后端）                                                            │
│  Session/Capability/Confirmation · ToolRegistry · TaskStore · EventBus             │
│  LlmAgent（一次流式请求 + 工具轮次 + 人工批准）                                    │
└───────────────────────────────────┬───────────────────────────────────────────────┘
                                    │ 线协议 / NDJSON
┌───────────────────────────────────▼───────────────────────────────────────────────┐
│ 外部客户端（可选）：自动化、IDE 插件、未来独立前端                                 │
│  tools/list · tools/call · agent/subscribe · llm.*（后续补 UI 读模型）             │
└───────────────────────────────────────────────────────────────────────────────────┘
```

原则：

1. UI 不直接执行工具、不持有 HTTP/密钥；所有副作用经 `AgentHost`。
2. 后端不依赖具体控件；快照/事件是 UI 契约，控件只是消费者。
3. 外部前端不复制业务逻辑；它只读快照、发命令，和 Workbench 走同一套语义。
4. 默认只读；权限提升必须是本次编辑器进程内、用户显式操作，不落项目、不跨启动。

## 3. 前端计划（Workbench 2.0）

### 3.1 信息架构

| 区域 | 内容 | 优先级 |
|---|---|---|
| 会话栏 | 会话列表、重命名、删除、搜索、新建 | P0 已完成（G105：重命名/删除/搜索；G73a：下拉/新建/恢复） |
| 聊天流 | 用户/助手消息卡片、工具卡片、流式状态、错误卡片 | P0 已完成（G75 卡片 + G105 流式临时卡） |
| 批准区 | 待批准工具、参数摘要、允许/拒绝、批准历史、批量批准、偏好管理 | P0 已完成（G72 最小版 + G108 持久化 + G112 总是允许/拒绝 + G116 批量/偏好面板 + G118 后台按 id） |
| 计划区 | `task.plan` 步骤、当前步、失败原因、验收项、精确行定位 | P1 已完成（G74 计划卡 + G116 行映射/像素滚动） |
| 上下文区 | 当前场景、选中节点、打开脚本、最近文件、token 预算 | P1 已完成（G129；最近文件限场景元数据） |
| 结果区 | Diff、Problems、运行日志、截图/视觉证据 | P1 已完成（G130 截图预览；Diff/Problems 已有） |
| 设置 | endpoint/model/key、max steps、权限、视觉开关 | P0 已完成（G128 视觉开关；其余已有） |

### 3.2 交互要求

- 一条 assistant 消息里的多个 tool_call 必须显示为独立卡片；每张卡片有
  `pending/running/ok/failed/rejected` 状态。
- 写工具默认进入 `waiting_approval`；卡片展示工具名、参数摘要、影响范围、
  过期时间；允许/拒绝后卡片状态立即变化。
- 计划步骤与工具卡片可互相跳转：G105 已做页级（plan→Tasks、tool→Activity）；G111 已做工具卡按 `call_id` 滚动到 Activity 行并写 `focused_call`；G116 已做计划步骤 `step_id → line` 映射、`focused_step` 与真实像素滚动（G6 headful 两条 scroll 断言）。
- 错误必须可恢复：区分网络错误、工具错误、确认过期、用户取消、预算耗尽。
- 会话切换不丢流：后台会话继续跑，切回来能续看；这一点要求后端多会话。

### 3.3 UI 与后端契约（当前）

| 区域 | 读 | 命令 |
|---|---|---|
| 会话栏 | `llm_chats()` → `active_id/title/chats[]`（每项带 `busy/phase`） | `llm_new_chat(title)`、`llm_select_chat(id)`、`llm_rename_chat(id,title)`、`llm_delete_chat(id)`；新建/切换不再因别的会话 busy 被拒 |
| 聊天流 | `llm_history()`、`llm_state()` | `llm_ask(prompt, session_id)`、`llm_cancel()`；`llm_state` 只给 active |
| 批准区 | `llm_state().pending_approval`、`tool_preferences`、`llm_pending_approvals()`（全部会话） | `llm_approve(approve, reason, remember, preference)`、`llm_approve_chat(chat_id, …)`、`llm_approve_all(…)`、`llm_forget_preference`、`llm_clear_preferences`、`llm_cancel_chat(chat_id)` |
| 设置 | `llm_describe()`（含 `capabilities`、输入/输出单价） | `llm_configure(options)`、`set_host_tier(tier)` |
| 外部 UI | `agent/ui_state`（会话/LLM/卡片/任务） | `agent/ui_command`（new/select/rename/delete、ask/cancel/retry、approve/reject/approve_all/reject_all、set_tier、configure；approve/cancel 可带 `chat_id`，retry 可带 `call_id`） |
| Tasks | `get_snapshot().task` | 通过 `task.*` 工具，UI 不直接写 TaskStore |
| Activity | `get_recent_calls(64, chat_id="")`、`llm_state().trace/cost` | 只读；工具调用由 AgentHost 记录 |

约束：UI 只读快照 + 发命令，不拼 HTTP、不解析存储文件；后端新增字段必须向后兼容，
不能让旧 Workbench 读新字段时崩。

### 3.4 不做

- 不把聊天做成 Markdown 富文本渲染器；先保证状态、证据、操作可读。
- 不在 UI 里复制工具参数校验；错误以后端为准。
- 不默认展示全部 121 个工具名；按能力/任务折叠。

## 4. 后端计划（Agent Core）

### 4.1 领域对象

| 对象 | 归属 | 关键字段 | 现状 |
|---|---|---|---|
| `AgentSession` | AgentHost | id/tier/capabilities/cancel | 已有 |
| `Conversation` | ChatStore | id/title/messages/approvals/tool_preferences/created/updated | G73a + G108 + G112 |
| `ToolCallRecord` | LlmAgent/Audit | call_id/external_call_id/chat_id/tool/status/result/args_preview | G111 已在宿主保留最近 64 条 |
| `Approval` | LlmAgent | token/tool/args/expires/decision/preference | G72 内存态 + G108 持久化 + G112 偏好 |
| `TurnTrace` | LlmAgent | round/model/tokens/latency/status/cost | G113 |
| `Task` | TaskStore | steps/acceptance/evidence | 已有 |
| `ContextPack` | 新增 ContextBuilder | files/scene/symbols/token_budget | 无（G73b） |
| `Event` | AgentHost | seq/type/data | 已有 |

### 4.2 能力清单

1. **会话与持久化**：多 Conversation、消息增量落盘、崩溃恢复、按项目隔离。
2. **上下文构建**：系统提示 + 项目摘要 + 当前场景/选择 + 最近工具结果 +
   用户显式引用；token 预算与裁剪策略可观测。
3. **计划-执行-验证**：`task.plan` 强制/建议使用；每步执行后调用
   `task.verify`；失败进入修复轮；最大轮次与预算。
4. **审批策略**：只读自动、写工具逐次/按会话批准、危险工具额外确认；
   G112 已做“本会话此工具总是允许/总是拒绝”，G116 完成批量批准/拒绝与偏好管理面板，G118 支持后台会话按 id 批准/取消，G147 给等待中的批准加默认 60 秒有效期并在到期后自动拒绝；G148 把“谁能用哪些工具”提升为项目级角色策略（默认拒绝、deny 优先、会话角色持久化、工具面裁剪 + 执行硬拦截）。
5. **多模型适配**：OpenAI-compatible 为第一条；G109 已提供模型能力表（工具/视觉/上下文）
   和 `configure.capabilities` 覆盖，G113 已给输入/输出单价与逐轮成本估算；
   `tools=false` 已在 G136 裁剪工具面；降级、缓存、限流、多模型路由与会话预算已由 G136–G138/G145/G77 补齐；不在 UI 里硬编码模型名。
6. **可观测性**：每轮请求的 tokens、耗时、工具耗时、失败分类、事件回放；
   G107 已提供 `agent/stats` 的 Agent/LLM/会话/外部桥聚合，G113 已提供逐轮 trace 与成本。
7. **外部前端契约**：G106 已提供 `agent/ui_state`、`agent/ui_command`（token 鉴权），G107 已提供轻量 `agent/stats`；G115 已提供最多 8 个连接的连接级授权、订阅与游标隔离；G117 已做每连接独立 bridge session、工具调用配额 600/min、断连释放 session；G121 已补可选 TLS；G123 已补持久化配额；G124 已补 mTLS 与证书热轮换；G125 已补账本崩溃一致性；远程鉴权仍未做。

### 4.3 下一步服务切分

| 服务 | 职责 | 首个交付 | 明确不做 |
|---|---|---|---|
| `ContextBuilder` | 组装系统提示、工程摘要、当前场景/选择/脚本、最近工具结果；给出 token 估算与裁剪理由 | G73b：`context.preview` + UI 上下文面板 | 不执行工具、不改场景 |
| `PlanRunner` | 把 `task.plan` 步骤推进到工具调用，再走 `task.verify`；失败进入修复轮/预算停止 | G74：计划卡片 + 自动验证 | 不替代 LlmAgent 的流式循环 |
| `ChatPresentation` | 把 `llm_history` 转成消息/工具/批准/错误卡片模型 | G75：卡片协议 + Workbench 渲染 | 不持久化、不判断工具成功 |
| `ExternalUi` | 对外暴露 `ui_state`/`ui_command`、多客户端连接隔离、鉴权、每连接会话与配额 | G106：单客户端 UI 契约；G115：最多 8 连接与每连接游标；G117：独立 session/600 次每分钟工具配额；G121：可选 TLS；G123：持久化配额；G124：mTLS/证书热轮换；G125：账本崩溃一致性 | 不复制业务规则；远程鉴权未做 |
| `ModelCatalog` | 模型能力（工具/视觉/上下文）与成本估算 | G109：能力表 + 覆盖；G113：逐轮 trace + 单价估算 | 不在 UI 硬编码模型名 |

## 5. 里程碑

| 里程碑 | 主题 | 交付 | 验收 |
|---|---|---|---|
| **G72** | 可写路径与人工批准 | 运行时权限切换；LLM 遇确认门暂停；Workbench 允许/拒绝；拒绝后继续对话 | `tests/g72_approval.py` + G5/G6 回归 |
| **G73a** | 会话持久化 | ChatStore、会话列表/恢复/切换、消息清洗；Workbench 会话下拉 | `tests/g73_chat.py` 两进程重启恢复（已做） |
| **G73b** | 上下文构建 | ContextBuilder、token 预算、裁剪可视化 | 已做：紧预算丢旧回合、超长最新回合截断、`ContextPanel` |
| **G74** | 计划-执行-验证 | 计划卡片、`task.verify` 自动闭环、失败修复轮、预算停止 | G74 happy path；G126 补修复轮/预算停止真机验收与 Workbench 停止原因 |
| **G75** | Workbench 2.0 | 消息/工具卡片、批准历史、计划联动、错误卡片、上下文面板 | 已做卡片与原文切换；G105 补键盘可达性/卡片详情/页级跳转 |
| **G105** | Workbench 产品补全 | busy 文案/禁用、会话重命名/删除/搜索、卡片详情与定位、流式临时卡 | G6 48/0（headless+headful）、G73 22+15、G75 43/0 |
| **G106** | 外部 UI 契约 | `agent/ui_state` 读模型 + `agent/ui_command` 单客户端命令面 | G7 真机 PASS、G6 48/0；多客户端后由 G115 补连接级隔离 |
| **G107** | 统一只读指标 | `agent/stats` 汇总 Agent/LLM/会话/外部桥统计，剥离正文、卡片与工具 schema | G7 真机 PASS、G6 48/0；多客户端后由 G115 补连接统计 |
| **G108** | 审批历史持久化 | 每会话保存 `approvals`，批准/拒绝即写盘，切换/重启恢复，清空会话同步清空 | G73 28+16（G111–G114 后 57+17）、G6 48/0（后 57/0）、G7 PASS、G75 PASS |
| **G109** | 模型能力表 | `capabilities` 暴露工具/视觉/上下文声明，`configure` 可覆盖；`auto` 视觉按已知能力门控 | G7 PASS、G6/G73/G75/G99 回归 PASS；工具面仍 117/12 |
| **G110** | Workbench 能力展示 | 设置对话框新增 `LLMCapabilities` 只读标签，打开/保存时按能力表刷新 | G6 新增 5 项 UI 断言 PASS；工具面仍 117/12 |
| **G111** | 调用轨迹与精确行定位 | 最近 64 条宿主调用、参数预览、external/host call id、卡片按行滚动 | G6 57/0（`activity_call_id`、`card_locate_exact`、`activity_trace`） |
| **G112** | 按工具审批偏好 | 每会话 `tool_preferences`、always allow/deny、`rejected_by_preference`、审批记录 `preference` | G72 30/0、G73 57+17/0、G6 57/0 |
| **G113** | 逐轮 trace 与成本 | 每请求 token/耗时/状态、输入输出单价、`llm_state.trace/cost`、Activity 展示 | G73 trace/cost 5 项 PASS、G6 `activity_trace` |
| **G114** | 多会话并行 | 每 chat 一个 LlmAgent、后台飞行、`llm_chats.busy/phase`、切换/新建去全局 busy | G73 parallel 12 项 + 重启恢复 17/0、G6 57/0 |
| **G115** | 多客户端外部桥 | 最多 8 连接、每连接授权/订阅/游标、响应按 connection_id 路由、第 9 个拒绝 | G115 17/0、G13 14/0、G43 15/0 |
| **G116** | 批量审批与偏好管理 | `llm_approve_all`/`llm_pending_approvals`/偏好移除/清空；Workbench `ApprovalBatchRow`、`PreferenceList`；计划步骤 `step_id→line` 与像素滚动 | G73 77+17/0；G6 headless 65/0、headful 67/0（两条真实 scroll） |
| **G117** | 每连接会话与配额 | `initialize` 返回 `sessionId`；`tools/call` 绑定连接 session，跨连接拒绝；600 次/分钟工具配额；断连关闭 session；stats 增 `isolated_sessions/rate_limited_requests` | G115 25/0、G13 14/0、G43 15/0 |
| **G118** | 后台审批/取消 | `llm_approve_chat`/`llm_cancel_chat` 不切 active；G73 后台批准与取消；G6 真实窗口 Activity/Plan 滚动 | G73 77+17/0、G6 headful 67/0、G72 30/0 |
| **G120** | 跨会话审批收件箱 | Workbench `Approvals` 页：`ApprovalsList` 按 chat 列出等待调用；允许/拒绝不切 active；打开会话回到 Chat | G6 67/69、G73 93+17/0、G9 43/0 |
| **G121** | 外部桥 TLS | 可选 `--agent-external-tls-cert/key`；TLS 握手、证书校验、半配置 fail-closed；明文监听不变 | G121 PASS、G7 27/0、G115 25/0、G43 15/0、G13 14/0 |
| **G122** | LLM 网络线程 | `LlmStream` 自有 worker 跑 HTTP/SSE，主线程只 `poll` 回收线程、取增量；连接所有权主线程创建后移交 worker | G5/G7/G73/G74/G6 headless PASS |
| **G123** | 持久化配额 | 可选 `--agent-external-quota-file`；按 token hash 固定窗口账本，跨重启累计、窗口重置；每连接窗口仍先生效 | G123 PASS、G121/G7/G115/G43/G13/G5/G6 全过 |
| **G124** | 外部桥 mTLS/证书轮换 | `--agent-external-tls-client-ca`；引擎补丁 `server_mtls()`；`reload_external_tls` 热换新连接证书、旧连接不断；损坏轮换保留旧证书 | G124 PASS、G121/G7/G115/G43/G13/G123/G6 全过 |
| **G125** | 配额账本崩溃一致性 | `.tmp` + rename 保存；启动从 `.tmp` 恢复；损坏主账本 fail-closed；`agent/stats.external.quota_recovered` | G125 PASS、G123/G121/G7/G115/G43/G13/G6 全过 |
| **G126** | 计划修复轮与预算停止 | 真机验证失败步骤重试、`max_repair_rounds` 耗尽停止；Workbench 新增“任务已停止”错误卡与状态栏停止原因 | G126 repair/budget PASS、真实模型 6/0、G74/G75/G6 全过 |
| **G127** | 停止卡重试上一条 user | 从最后一条 user 重发，截断失败轮；`llm_retry()` + `CardRetry`，步骤/工具计数归零 | G127 八项 markers PASS、G126/G74/G75/G6 全过 |
| **G128** | Workbench 视觉开关 | 设置里新增 `auto/always/never`；保存到 `llm_configure` 与 `EditorSettings`，启动恢复 | G128 15 项 markers PASS、G127/G126/G75/G6 全过 |
| **G129** | 上下文面板补全 | `ambient` 增加选中节点/当前脚本/打开脚本/最近场景；打开面板即时刷新 | G129 13 项 markers PASS、G126/G127/G128/G75/G6 全过 |
| **G130** | 结果区截图预览 | 工具卡按 `image_path` 渲染缩略图，详情显示大图；base64 不进入卡片签名 | G130 9 项 markers PASS、G129/G128/G127/G126/G75/G6 全过 |
| **G131** | Workbench 每步图片预算 | `LLMMaxImages` 0–8 暴露到设置面板，保存到 `llm_configure` 与 `EditorSettings`，启动恢复 | G131 16 项 markers PASS、G128/G130/G129/G75/G6 全过 |
| **G132** | 失败工具调用重试 | `llm_retry_tool(call_id)` 删除旧 tool 结果、同参数重跑并续跑；工具卡 `CardToolRetry`；`ui_command action=retry` | G132 21 项 markers PASS、G126/G127/G128/G129/G130/G131/G75/G6 全过 |
| **G133** | 按会话资源面板 | 从 `tool_calls` 提取 `{path,kind,tool,action,count}`；Workbench `Resources` 页最新优先、双击定位文件系统；`llm_state.resources` / `ui_state.llm.resources` 同源；切会话强制刷新 | G133 20 项 markers PASS、G132/G131/G130/G129/G75/G6/G9 全过 |
| **G134** | 外部 UI 后台会话重试 | `ui_command retry` 接受 `chat_id`，按需加载目标 `LlmAgent`、不切 active；`llm_retry_chat` / `llm_retry_tool_chat`；未知会话 `precondition_failed` | G132 扩到 35 项 markers PASS，后台重试/active 不变/历史隔离均覆盖 |
| **G135** | 外部桥远程绑定鉴权门 | `--agent-external-bind`；非回环强制 16+ token + TLS cert/key，mTLS 可选；日志/stats 暴露 bind/remote/remote_auth | G135 PASS 真机 TLS 1.2 + 客户端证书；G7/G121/G124 全过 |
| **G136** | 工具能力降级 | `capabilities.tools=false` 时 `_build_tools` 返回空，请求不带 `tools`/`tool_choice`；纯文本模型可正常完成 | G7 扩测：有工具、无工具、清空 override 恢复工具三段 PASS |
| **G137** | 模型故障降级 | 同 endpoint `fallback_model`；无文本/无工具调用的失败自动重试一次；Workbench 设置 + `EditorSettings` 持久化；state 暴露 `request_model`/`fallback_used` | G7 mock 503→备用模型 PASS；G131 设置回读 PASS |
| **G138** | 每会话模型请求限流 | `max_requests_per_minute` 0–120，固定 60 秒窗口；超限 `rate_limited` 且不发 HTTP；state 暴露剩余额度；Workbench 设置持久化 | G7 两轮允许、第三轮拒绝且 mock 只有 2 请求；G131 设置回读 PASS |
| **G139** | 资源面板扫工具结果 | `role=tool` 结果 JSON 按 `tool_call_id` 映射工具名；路径键白名单、2 MiB/4000 节点预算、同调用去重；结果里才出现的文件进 `Resources` | G133 6 条资源 PASS（结果路径、工具/类型、去重、树触碰、G140 大图）；G126 repair/budget PASS |
| **G140** | 结果区缩略图缓存与像素上限 | 预览按 `path + mtime + size` 缓存，最多 24 条；超过 1024 像素按最长边缩放；卡片与详情共享，`preview_cache_stats` 暴露命中/缩放/淘汰 | G140 1600×900→1024×576、详情命中 PASS；G130/G133/G6 PASS |
| **G141** | 每轮图片总预算 | `max_images_per_turn` 0–64，跨所有步骤累计；入队即丢超限图，请求前二次修剪；state 暴露本轮已发/剩余/丢弃；Workbench 设置持久化 | G99 两轮只发 1 张、丢 1 张 PASS；G131 设置回读 PASS；G5/G6/G7 PASS |
| **G142** | 失败工具编辑参数重试 | `retry_tool(call_id,args,override_args)` 同步改写 assistant `tool_calls` 后执行；详情窗 JSON 编辑 + 校验；`ui_command retry args`；返回 `args_edited` | G132 17 项编辑 markers + 10 项外部 markers PASS；G6/G5 PASS |
| **G143** | 外部桥 per-client token 与吊销 | `--agent-external-clients-file`（数组/对象）；initialize 返回 `clientId`；`reload_external_clients` 重读文件并按 token/身份吊销连接；`stats` 暴露 `client_auth/configured_clients/clients` | G143 34/0；G115 25/0、G135 PASS、G7 PASS |
| **G144** | 外部桥持久配额按客户端 | `_quota_key_for_connection` 优先 `client:` + id 哈希；legacy token / 匿名保持原 key；`stats.quota_dimension`；同一 id 换 token/重连仍同桶 | G144 14/0（Alice 3 + Bob 3 全过、Alice 第 4 次拒、账本 2 桶 `[3,4]`）；G123/G143/G115 PASS |
| **G145** | 引擎内 LLM 精确响应缓存 | 显式开启；key 为 endpoint + key hash + 完整 body 的 SHA-256；TTL/LRU；只缓存无 tool calls、无图片、无 `role=tool` 历史的最终文本；命中不发 HTTP，`poll()` 走正常完成路径；trace 记 `cache_hit` / `saved_*`，成本为 0 | G145 41/0（11 次 HTTP：首问/命中/关闭/过期/淘汰/工具两轮）；G5/G99/G7 PASS |
| **G146** | 外部桥 per-client 权限/配额/过期 | clients 条目支持 `allow_tools`（精确/前缀/*）、`quota_limit`（0 继承全局，同时约束连接窗口与持久桶）、`expires_at`（Unix 秒，每请求拒绝）；`agent/ui_command` 需显式白名单；`tools/list` 保持共享快照；reload 更新存活策略并吊销过期连接 | G146 40/0；G143 34/0、G144 14/0、G7/G115 PASS |
| **G76-UI**（原 G76） | 多客户端会话隔离 | 每客户端独立 session、工具配额、断连释放已由 G117 完成；TLS G121、mTLS G124、per-client 身份/吊销 G143、工具范围/配额覆盖/过期 G146 已补 | G115 25/0、G13 14/0；G121 TLS、G124 mTLS、G143 34/0、G146 40/0 PASS |
| **G77** | 多模型与成本（完成） | 成本、缓存、限流、工具/视觉降级已由 G113/G136/G137/G138/G145 完成；G77 补 `model_routes`（plan/execute/vision）、最多 4 级 `fallback_models`、单轮/会话 USD 与 token 预算、trace 实际模型/route、Workbench 会话成本设置 | G7 `G77_MODEL_ROUTING=PASS`、`G77_BUDGET_POLICY=PASS`；G131 5 项；真实模型 base 故意无效、三路由有效，`REAL_FAILURES=0`；G5/G6/G126/G145 PASS；见 [154](154-g77-routing-budget.md) |
| **G147** | 审批超时自动拒绝 | 写工具等待批准时记录 `deadline=now+MIN(tool hint, approval_timeout_ms)`；`poll()` 到期自动拒绝并追加 `approval_expired` tool message；`approve()` 过期不执行；`llm_state` 暴露 `approval_timeout_ms`/`approval_expired_count`/`pending.timeout_ms`；Workbench 显示有效期与过期卡 | G72 48/0（含 `expire_card`、`expire_tool_closed`、`expire_no_file`），G5/G6/G7 PASS；见 [155](155-g147-approval-expiry.md) |
| **G148** | 项目级团队策略 | `.agent/team_policy.json` 的角色 `allow/deny`/默认拒绝；会话角色持久化；LLM 工具面按角色裁剪，执行入口 `policy_denied` 硬拦截；无 `chat_id` 的默认/外部会话用 `default_role`；Workbench 角色选择与策略热重载；无效策略 fail closed | G148 67/0（含 mock LLM 工具面不含写工具、强行调用被拒、坏 JSON 全拒、角色 UI 切换），G5/G6/G7/G72 PASS；见 [156](156-g148-team-policy.md) |
| **G149** | 多角色会话 | 最多 8 个角色/会话；所有选中角色 `allow` 并集，任一 `deny` 优先；未知/空角色忽略，空集合回退默认；`llm_set_roles` 校验；ChatStore 双写 `role`/`roles`；LLM 工具面与执行入口按角色集合；Workbench `ChatRolesMenu` 多选、状态、保底与无效策略禁用 | G149 72/0（含并集/deny/未知角色/持久化/mock 强行调用被拒/多选 UI/失败关闭），G148 67/0、G5/G6/G7/G72 PASS；见 [157](157-g149-multi-role.md) |
| **G150** | 只读父/子代理 | `agent.spawn/wait/cancel/list`；子代理 `sub-<n>` 临时 `LlmAgent`、独立消息上下文、不写 ChatStore；角色默认继承父角色，显式角色必须子集；工具面只留 `.read`，执行入口二次 `policy_denied`；每父会话 4 running、全局 16 条、`max_steps` 1..12、`timeout_ms` 5s..120s；父取消/删除/重置传播 | G150 15 请求、父 121 / 子 36、45 PASS/0 FAIL；G149 72/0、G5/G6/G7/G72 PASS；见 [158](158-g150-subagents.md) |
| **G151** | 子代理 Workbench | 第 2 个 Tab `Agents`（`AgentsStatus/AgentsList/AgentsLog/AgentsCancel`）；列表/详情展示状态、角色、步数、工具数、耗时、任务、结果、错误；运行中可取消；`llm_subagents` 增加 `task`/`elapsed_ms`，`ui_state.subagents` 与 `subagent_revision` 进入刷新 | G150 51/0（含 6 条 UI 断言）、G6 69/0（8 Tab）、G149/G5/G7/G72 PASS；见 [159](159-g151-subagent-workbench.md) |
| **G152** | 父/子代理共享预算 | `absorb_external_usage` 把子代理累计 token/USD 并入父会话并单列 `subagent_*`；`reported_*` 增量吸收；`remaining_budget` 返回已用/剩余/上限/耗尽；spawn 耗尽拒绝 `budget_exhausted`，否则收紧子代理 `max_session_*` 为 `min(配置, 父剩余)` | G150 53/0（新增 `parent_absorbs_child_tokens`、`parent_budget_blocks_spawn`）、G6 69/0、G149/G5/G7/G72 PASS；工具面仍 121/12；见 [160](160-g152-subagent-budget.md) |
| **G153** | 子代理 cancel/timeout 覆盖 | `agent.cancel` 工具入口（`call_tool_ex`）与 `status=timeout` 探针；mock 延迟 6.5 秒撞 5 秒超时；不改生产代码、不新增工具 | G150 17 请求、57 PASS/0 FAIL（4 条新断言）、`tools/check.py` OK；见 [161](161-g153-subagent-cancel-timeout.md) |
| **G78R** | 发布质量（取代原 G78 行） | 真实 `Northstar Studio` 工程 20 任务；503/未知工具/畸形 SSE/模型 fallback 四类故障；`tools/list`/`workspace.read`/`agent/snapshot` 20 ms p95 预算；portable 安装包与 install/uninstall 往返；`tools/release_gate.py` 一条命令总控 | 20/20、`G78R_FAILURES=0`、3 项 p95 全过、安装 19/19、`RELEASE_GATE=PASS`；见 [153](153-g78r-release-quality.md) 与 `docs/evidence/g78r/` |

## 6. 优先级

**P0（不做就不像产品）**

- G72 已做：权限切换 + 写工具批准。
- G73a 已做：会话持久化、切换与重启恢复；G73b 已做上下文预算与裁剪面板。
- G75 已做消息/工具/批准/错误/计划卡片，保留 `ChatLog` 原文视图；G105 补会话重命名/删除/搜索、busy 文案一致、按钮聚焦、卡片详情/页级定位和流式临时卡；G111 补工具卡精确行定位和最近调用轨迹；G114 补多会话后台并行。
- G74 已做计划-执行-验证 happy path；G126 已补修复轮/预算停止真机验收，并在 Workbench 聊天流与状态栏显示停止原因；G127 已让停止卡可重试最后一条 user 并截断失败轮；G128 已补 Workbench 视觉开关（P0 设置项全部完成）；G129 已补上下文面板的选中节点/当前脚本/最近场景；G130 已补结果区截图缩略图与详情大图；G131 已把每步图片预算暴露到 Workbench 设置；G132 已补失败工具调用的同参数重试与外部 `ui_command retry`；G133 已补按会话资源面板与文件系统定位；G134 已让外部重试支持后台 `chat_id`；G135 已补外部桥远程绑定鉴权门；G136 已补工具能力降级；G137 已补模型故障降级；G138 已补每会话模型请求限流；G139 已让资源面板扫描工具结果；G142 已补失败工具调用的参数编辑与重试；G143 已补外部桥 per-client token 与运行中吊销/轮换；G144 已把持久配额按客户端分桶；G145 已加引擎内 LLM 精确响应缓存（显式开启、精确 body、TTL/LRU、工具/图片/工具历史不缓存）。

**P1（明显提升效率）**

- 上下文构建器与 token 预算可视化。
- 计划与工具卡片联动。
- 外部前端读模型稳定化：G106 已做单客户端 `ui_state`/`ui_command`，G107 已做轻量 `agent/stats`，G115 已做最多 8 连接隔离，G117 已做每连接 session 与工具配额；G121 已做可选服务端 TLS；G134 已让 `ui_command retry` 支持后台 `chat_id`；G135 已补远程绑定鉴权门（16+ token + TLS，mTLS 可选）；G136 已补工具能力降级；G137 已补同 endpoint 备用模型降级；G138 已补每会话模型请求限流；G142 已让 `ui_command retry` 接受 `args`；G143 已补 per-client 身份映射与运行中吊销/轮换。
- 多模型能力表：G109 已提供声明与覆盖，G110 已在 Workbench 设置展示，G113 已做逐轮 trace 与成本估算；工具/视觉降级已补（G136–G137），限流已补（G138），缓存已补（G145），plan/execute/vision 路由与单轮/会话预算已补（G77）。
- 可观测性：G107 已提供 `agent/stats`，G113 已提供逐轮 trace 与成本拆分。
- 审批：G112 已做按工具 allow/deny；G116 已做批量批准/拒绝与偏好管理面板；G118 已做后台会话批准/取消；G147 已做 60 秒默认有效期与超时自动拒绝。

**P2（规模化）**

- 多客户端并发、鉴权、配额：连接级隔离/G117 已做；G121 已补 TLS；G123 已补持久化配额；G124 已补 mTLS 与证书热轮换；G125 已补账本崩溃一致性；G135 已补远程绑定鉴权门；G136 已补工具能力降级（tools=false 不发工具）；G137 已补模型故障降级；G138 已补每会话模型请求限流；G143 已补 per-client 身份/吊销/轮换，G144 已补持久配额按客户端分桶，G145 已补引擎内 LLM 精确响应缓存，G146 已补 per-client 工具范围/配额覆盖/过期。
- 成本统计、缓存、多模型路由与会话预算已由 G113 / G145 / G77 完成；审批超时已由 G147 完成；团队策略已由 G148 完成（项目级角色 + 默认拒绝 + 会话角色 + 工具面裁剪/执行拦截 + Workbench 选择与热重载），G149 把会话角色扩成多角色并集/deny 优先。G150 补只读父/子代理（`agent.spawn/wait/cancel/list`、独立上下文、子角色子集、`.read` 工具面与执行拦截、并发/步数/超时/取消传播），G151 补 Workbench `Agents` 页（列表/状态/角色/步数/耗时/任务/结果/取消）与 `ui_state.subagents`，G152 补父子共享预算账本（子代理用量并回父会话、spawn 按父剩余收紧、耗尽拒绝与 `subagent_*` 可观测），G153 补 `agent.cancel` 工具入口与 `status=timeout` 探针。G154 把团队策略落成内置职能角色包 `godot-team`（八个角色 + `preset` 加载 + 同名覆盖/自定义追加），`tests/fixtures/g154-project` 是最小参考配置。

## 7. 验收口径

- 每个里程碑必须有**真机**驱动，不用“模型自述”当判据。
- 写操作必须证明：批准前无副作用、拒绝后无副作用、批准后副作用可回读。
- UI 里程碑必须证明：控件存在、可点击、状态回读正确；headless 只作为补充。
- 会话/计划/上下文必须能跨重启恢复，且不把项目文件写脏。
- 性能：沿用 `docs/17` 的 20 ms p99 预算；新增每帧工作不得让空闲帧超预算。

