# 02 · v2 功能规格：按职能域拆解

> 状态：**G0 最终二进制连续 3 轮 10/10（1 MB patch p50 16.044 / 19.583 / 19.597 ms；1000 节点热查询 p50 3.330 / 4.603 / 3.567 ms；日志 `%TEMP%\g0-final-10.out`）；G1 内核已实现并验收（L2 32 + L3 83）；G2 patch 边界、`workspace.search`、`workspace.diagnostics`、CodeService 符号索引与 Git 检查点切片已实现并验收（103 项真机）；C6 游戏进程已补齐（3 档 × 20 断言，连续 3 次）；G3a 场景 `scene.mutate/open/save`、节点句柄（含 4096 上限）、按 `UndoRedo` 历史隔离的 `scene_version/base_version`、信号连接与参数签名校验、节点组与场景实例化 187 项、G3b 资源生命周期与异步导入（含 8 路径批量导入确认门）102 项已通过**。本文回答“每个职能域负责什么、接口是什么、状态归谁、
> 失败怎么表现、怎么验收”。实现顺序和阶段见 [00-plan.md](00-plan.md)，G0 的最小切片见
> [01-g0-contracts.md](01-g0-contracts.md)，G1 证据见 [05-g1-acceptance.md](05-g1-acceptance.md)，G2 切片证据见
> [06-g2-patch-acceptance.md](06-g2-patch-acceptance.md)。三份文档冲突时：01 管 G0 参数，本文管长期职责，
> 00 管阶段；冲突必须先改文档再改代码。

## 0. 阅读方式

| 你要做的事 | 先读 |
|---|---|
| 起模块、接编辑器、加 Dock | §1、§3、§11 |
| 加一个工具 | §3、§4，再读对应职能域 |
| 改代码/补丁/诊断 | §5 |
| 改场景/资源/Undo | §6、§7 |
| 起游戏、截图、注入输入 | §9 |
| 接模型、改 Agent 循环 | §10 |
| 接外部 MCP/JSON-RPC | §12 |
| 做测试、性能、发布 | [03-quality-gates.md](03-quality-gates.md) |

本文的“必须”是验收条件；“应该”是实现建议；“可以”是允许的扩展。不要用“以后再说”
绕过必须项。

---

## 1. 系统总览

### 1.1 进程与生命周期

```text
Godot Editor 进程
┌─────────────────────────────────────────────────────────────┐
│ main thread                                                 │
│  ├─ AgentHost（SCENE 级单例，模块注册时创建）                │
│  ├─ AgentDock（EditorDock，仅 TOOLS_ENABLED）                │
│  ├─ Session / TaskStore / ToolRegistry                      │
│  ├─ SceneService / ResourceService / EditorService          │
│  ├─ RuntimeService（进程句柄与状态机；不阻塞帧）             │
│  └─ Workbench（聊天/轨迹/Diff/Problems）                     │
│                                                             │
│ io thread（仅外部适配时存在）                                │
│  └─ socket / SSE / JSON-RPC 解析 → 投递完整事件到 main       │
│                                                             │
│ worker（纯数据，可选）                                       │
│  └─ 文件索引 / diff / token 估算 → 投递不可变结果            │
└─────────────────────────────────────────────────────────────┘
```

启动顺序：

1. 模块 `register_types` 在 `MODULE_INITIALIZATION_LEVEL_SCENE` 注册 `AgentHost` 单例；
2. `AgentHost` 在首帧或编辑器 dock manager 可用时创建 `AgentDock`；
3. dock 只读 `AgentHost::snapshot()`，不直接持有 Session / ToolRegistry；
4. 用户输入或外部请求创建 `Session`；G0 可手工创建；
5. 工具执行只发生在 main thread；异步工具返回 `run_id`/`task_id`，完成事件回 main；
6. 模块反初始化：先停所有 Runtime 子进程，再释放 dock，再摘单例，最后删对象。

### 1.2 状态所有权

| 状态 | 唯一所有者 | 线程 | 持久化 | 释放时机 |
|---|---|---|---|---|
| 模块单例、能力位、运行配置 | `AgentHost` | main | EditorSettings（仅配置） | 模块反初始化 |
| 会话、消息、任务步骤 | `Session` / `TaskStore` | main | 可选 `user://agent/sessions` | 会话关闭或模块退出 |
| 工具定义、schema、可见性 | `ToolRegistry` | main | 代码内注册 + specs 生成物 | 模块退出 |
| 文件索引、hash 缓存 | `WorkspaceIndex` | worker 产出，main 消费 | 可重建 | 文件变更/会话结束 |
| 当前场景、句柄租约 | `SceneService` | main | 不持久化句柄 | 场景关闭/撤销/会话结束 |
| 资源强引用、导入任务 | `ResourceService` | main | 资源文件本身 | 句柄释放/任务结束 |
| 游戏进程、日志、截图 | `RuntimeService` | main 管状态，worker 收尸 | `user://agent_runs/` | 停止/超时/退出 |
| 模型请求、流式缓冲 | `LLMSession` | io/worker + main 投递 | 不持久化密钥 | 请求结束/取消 |
| UI 展示快照 | `Workbench` / `AgentDock` | main | 无 | 面板销毁 |

**禁止**：两个对象同时拥有同一状态；UI 直接改 Session；工具直接改另一个工具的缓存；
跨线程传递裸 `Object*` / `Ref` 给 worker。

### 1.3 依赖方向

```text
ui ─────────┐
protocol ───┼──> core ──> (无)
tools ──────┼──> workspace / scene / resource / runtime / editor
llm ────────┘
runtime ───────> core + 引擎 OS/SceneTree API
scene ─────────> core + 引擎 scene API
workspace ─────> core + 引擎 FileAccess/ResourceLoader
```

规则：

- `core` 不 include `editor/`、`tools/`、`ui/`；
- `tools` 不 include `ui/`；工具返回值不包含控件指针；
- `runtime` 不 include `editor/`；游戏进程路径不依赖编辑器单例；
- `ui` 只读 `AgentHost` 提供的快照和命令接口，不反向被工具依赖；
- `protocol` 只做适配，不实现第二套工具循环；
- 任何跨层调用先问“这个状态归谁”，再决定接口。

### 1.4 模式

| 模式 | 进程 | 可用域 | 默认能力 |
|---|---|---|---|
| `editor` | 带 `--editor` 的编辑器进程 | workspace / scene / resource / editor / runtime / git / task | 只读 |
| `game` | 无 `--editor` 的项目进程 | runtime 读侧 / logs / 游戏命令桥 / 受限 workspace | 只读 |
| `headless` | `--headless` 编辑器 | 除截图/视口注入外的编辑器域 | 只读 |

模式由 `Engine::is_editor_hint()` 和启动参数共同决定，不用 `EditorInterface` 单例是否为空判断
（v1 已踩过：游戏进程里该单例非空但转发会崩）。`headless` 只描述**编辑器**；无 `--editor`
的游戏进程即使带 `--headless` 也报 `game`。

---

## 2. 产品与任务职能

### 2.1 负责

- 把用户目标转成可执行步骤，维护任务状态；
- 在每一步记录“做了什么、证据是什么、下一步是什么”；
- 失败时区分“工具失败 / 验收失败 / 外部阻塞”，不把失败写成成功；
- 在危险修改前触发 Git 检查点（G2 起；当前由 agent 显式调用 `git.checkpoint`，
  自动在 patch 前触发尚未拍板）；

### 2.2 不负责

- 不直接操作场景/文件；必须通过工具；
- 不替模型编造工具结果；
- 不在任务状态里保存密钥、完整日志或大段二进制。

### 2.3 任务状态机

```text
idle
  → planning       生成步骤和验收
  → executing      调工具
  → verifying      诊断/运行/截图/读回
  → repairing      同一失败第二次换策略
  → done           task.verify 记录全部验收通过（无验收项时 results=[]）
  → failed         不可恢复，保留证据
  → cancelled      用户/超时取消
```

约束：

- 进入 `done` 前必须有 `task.verify` 的成功结果；`passed=true` 的验收项必须引用本任务步骤中成功执行过的工具调用 `call_id`；
- 无验收项的计划允许 `task.verify` 传空 `results` 直接收口，避免没有验收项的任务永远停在 `verifying`；
- `done` 不是终态锁：再次 `task.plan` 会替换计划并回到 `planning`；
- 任务保留由 `task.cleanup` 控制：按 `max_tasks` 总条数或 `older_than_ms` 最后更新时间清理，任何会话的 `current_task` 永不删除；`dry_run` 只报告 `would_remove`；
- `repairing` 不允许无限循环；同一错误码连续两次无新证据 → `failed`；
- 每个写步骤必须绑定 `step_id`，工具结果回填该步骤；
- 取消是协作式的：`cancel_requested` 在每个工具边界检查；已开始的不可中断操作如实完成并记录。

### 2.4 任务数据

```text
Task {
  id, title, state, created_at, updated_at
  steps[]: {
    id, intent, tool, match{}, args_digest, state,
    result_digest, evidence[], error_code, started_at, ended_at
  }
  acceptance[]: { description, evidence[], passed, note, verified_at }
  checkpoint_ids[]
}
```

`match` 是工具参数的顶层子集，用来区分同一工具的不同步骤（例如两次
`workspace.read` 分别读不同文件）；空对象表示只按工具名匹配。`args_digest` /
`result_digest` 只存摘要，不存完整参数和文件内容；`args_digest` 在步骤真正命中时
由实际参数回填。证据存路径、sha256、截图引用、日志行号；验收证据存成功工具调用的
`call_id`、工具名和时间。

### 2.5 验收

- 任务状态可从 UI 和 `task.status` 读取；任务本身仍只在进程内存，刷新不丢、重启会丢；
- 任一 `done` 任务的每个验收项都有 `task.verify` 写入的证据引用；无验收项的任务可空结果收口；
- `task.verify` 的 `passed=true` 只接受本任务步骤里的成功 `call_id`，不接受模型自报；
- 取消后不再发起新工具调用；已完成的写操作可撤销/可回滚；
- 失败任务保留第一个根因和最后一次尝试，不覆盖。

---

## 3. 核心、会话与能力位

### 3.1 负责

- 模块生命周期、单例、启动参数；
- 会话创建/关闭、模式（editor/game/headless）；
- 能力位计算、工具可见性、确认门；
- 统一错误码、取消令牌、时钟与预算。

### 3.2 能力位

v2 按“域 + 读/写/控制”命名，不沿用 v1 的 `fs.*` 细碎命名：

| 能力位 | 允许 | 默认 |
|---|---|---|
| `workspace.read` | 读文件、搜索、诊断 | 只读档授予 |
| `workspace.write` | patch、创建/删除文件 | 写档授予 |
| `scene.read` | 查询场景/节点/属性 | 只读档授予 |
| `scene.write` | 创建/删除/改属性/信号/保存 | 写档授予 |
| `resource.read` | 查询/加载资源 | 只读档授予 |
| `resource.write` | 创建/改属性/保存/导入 | 写档授予 |
| `editor.read` | 读编辑器状态/选中/日志 | 只读档授予 |
| `editor.control` | 切屏、选中、命令、撤销/重做 | 写档或危险档 |
| `runtime.read` | 运行状态、日志、截图读取 | 游戏/只读档 |
| `runtime.control` | 起停游戏、注入输入、时间、命令 | 危险档 |
| `git.write` | checkpoint/restore | 危险档（G2 起） |
| `task.write` | 计划/状态写入 | 会话内授予 |

规则：

- 工具必须声明**恰好一个**主 capability；需要多个时在 `requires[]` 里列全；
- 未授权工具不出现在工具清单，不返回“存在但禁止”（避免模型反复试）；
- 能力位只能由启动档/用户确认提升，工具不能给自己授权；
- 确认门只由 dispatcher/AgentHost 一处签发，工具只读 `confirmed`，不得自造 token。

### 3.3 启动档

| 档位 | 能力 | 用途 |
|---|---|---|
| `read-only` | `*.read` + `task.write` | 默认；审查/问答 |
| `write` | + `workspace.write` / `scene.write` / `resource.write` / `editor.control` | 日常开发 |
| `danger` | + `runtime.control` / `git.write` | 运行游戏、回滚、危险操作 |
| `full` | 全部（仍不含任意 shell/内存写） | 测试/受控调试 |

### 3.4 会话

```text
Session {
  id, mode, capabilities[], created_at,
  task_store, workspace_snapshot, scene_snapshot,
  runtime_runs[], cancel_token
}
```

- 一个编辑器进程可有多个只读会话；写会话默认串行，避免两个 agent 同时改同一场景；
- 会话关闭时释放句柄租约、取消未完成请求、停止自己启动的游戏进程；
- 会话不持有 UI 控件；UI 通过快照订阅。

### 3.5 取消与超时

- `CancelToken` 是原子标志 + 原因；工具在开始前和可分割步骤间检查；
- `deadline_ms` 是软截止；超时返回 `timeout`，已产生的副作用必须报告；
- 不可中断操作（脚本执行、原子替换）不得假装取消；完成后返回真实耗时；
- 取消后不再派发新工具；已排队未开始的调用直接返回 `cancelled`。

> G1 证据：调用前取消、runtime 子进程停止已验；执行中取消与“200 ms 内不再开始”的计时断言未验，
> 边界见 [05-g1-acceptance.md](05-g1-acceptance.md) §6。

### 3.6 验收

- 只读档下写工具不可见，直接调用返回 `not_visible`（不是 `invalid_params`）；
- 同一会话不能同时有两个写事务提交；第二个返回 `busy`；
- 取消后 200 ms 内不再有新工具开始；已开始的在完成后返回 `cancelled` + 实际结果；
- 模块反初始化后无残留游戏进程、无静态对象析构崩溃。

---

## 4. 工具执行职能

### 4.1 负责

- 注册工具、生成 schema、计算可见性；
- 参数校验与类型收敛、dry-run、确认门、Undo 接缝；
- 统一结果信封、错误码、耗时、审计轨迹；
- 批量执行与失败原子性（G3 起）。

### 4.2 不负责

- 不实现业务逻辑；工具实现属于各职能域；
- 不解析模型自然语言；LLM 解析属于 §10；
- 不直接写 UI；结果由 Workbench 渲染。

### 4.3 工具定义

```text
ToolDef {
  name: StringName             // workspace.read
  summary: String              // <= 40 字，给模型看
  capability: StringName
  requires: StringName[]       // 额外能力，默认空
  tier: T1|T2|T3
  undo: bool
  dry_run: bool
  async: bool
  thread: main|worker
  editor_only: bool           // 游戏进程不可见；G3a 起
  params: ParamSpec[]
  returns: FieldSpec[]
  errors: StringName[]
}
```

规则：

- `name` 稳定、点分、全小写；不随 UI 文案变；
- `summary` 说“做什么”，不说“怎么实现”；
- `params` 必须有类型、是否必填、默认值、范围/枚举；不靠文档猜；
- 工具不能在运行时改变 schema；需要动态字段时用 `oneOf` 明确列出；
- 同一名字只能注册一次；重复注册是启动错误，不静默覆盖。

G2 起，产品工具的上述元数据以 `specs/tools/*.toml` 为单一来源：
`tools/gen-tool-specs.py` 生成 `engine/modules/agent/register_tools.cpp`，
`tools/gen-tool-specs.py --check` 校验生成物与能力位没有漂移。
`ToolDef` 里尚未落地的 `returns`/`errors` 字段暂不生成，等 G3 需要 schema 时再加。

### 4.4 调用流程

```text
validate envelope
  → resolve tool by name + capability
  → validate args (type/range/unknown key)
  → if tool.dry_run && call.dry_run: build preview only
  → if needs confirmation && !confirmed: return confirmation_required
  → execute on declared thread
  → map result/errors
  → attach elapsed_ms, undo_seq, warnings
  → audit log (name, args_digest, code, ms, undo_seq)
```

禁止：

- 工具内部再解析 `dry_run` / `confirm` / `timeout_ms`；
- 未知参数静默忽略；
- 异常转成 `ok=true`；
- 工具自己签发确认 token；
- 从工具里直接调用另一个工具的公开入口绕过 registry（需要复用时抽内部函数）。

### 4.5 dry-run 与确认

- `dry_run=true` 必须返回“将会发生什么”，不是当前值；
- 不可撤销操作必须 `confirm=true`；确认门由 dispatcher 签发一次性 token；
- `dry_run` 不得产生文件、场景、进程、网络副作用；
- 确认失败不能消耗 token；同一 token 重试只能成功一次，重复使用返回 `unknown`。

### 4.6 结果信封

```text
ToolResult {
  ok, code, message, data,
  undo_seq, elapsed_ms, warnings[],
  truncated, next_cursor
}
```

- `ok=false` 时 `data` 仍可带修复信息（`param`、`expected`、`got`、`fix`）；
- 长文本必须分页；`truncated=true` 时必须有 `next_cursor` 或明确“不可继续”；
- 二进制走引用/路径，不塞进 JSON 字符串（外部适配层可再编码）。

### 4.7 并发与批量

- 工具默认串行；`async=true` 返回 `task_id`/`run_id`，完成事件回投；
- 批量 `tools.batch` 只在外部协议层存在；G0 不做；
- 批量默认原子：任一失败回滚已完成的可撤销步骤；不可撤销步骤必须在开始前拒绝整批；
- 同一会话的写操作串行；读操作可以并行，但结果必须带快照版本。

### 4.8 验收

- 每个工具在 `tools.list` 的元数据与 `ToolDef` 一致；
- 未知参数、类型错误、范围错误都返回 `invalid_params` 且指出 `param`；
- dry-run 前后文件 sha256、场景节点数、进程列表不变；
- 确认门重复使用不产生第二次写；
- 工具审计日志可按 `call_id` 追到结果与 undo_seq。

---

## 5. 工作区与代码职能

### 5.1 负责

- 文件读取、搜索、索引；
- 统一 Diff 的解析、预览、冲突检测、原子落盘；
- GDScript 诊断与只读符号索引；
- Git 检查点与恢复（G2 起）；
- 为模型提供“项目里有什么”的结构化摘要。

### 5.2 不负责

- 不执行用户脚本（属于 §9/脚本执行工具）；
- 不修改场景（属于 §6）；
- 不做任意 shell、不做包管理器安装；
- 不读取项目外的凭据/系统目录。

### 5.3 路径沙箱

允许：

- `res://...` → 项目根；
- 裸相对路径 → 项目根；
- `user://agent/...` → 仅 agent 自己的运行目录。

拒绝：

- 绝对路径、盘符、UNC、`file://`；
- 规范化后跳出项目根的 `..`；
- 符号链接/junction 指向项目外；
- `.git/`、`.godot/` 的普通读写；唯一例外是 agent 自己的
  `.godot/agent/` 事务备份目录，只允许内部事务代码写，不作为工具参数暴露。

### 5.4 文件读取

- 文本模式上限 4 MiB；超过 `too_large`；
- UTF-8/UTF-8 BOM；其他编码 `decode_failed`；
- 返回 `bytes`（磁盘）、`text`（解码后）、`truncated`、`next_offset`；
- 不静默替换非法字符；不把二进制当文本；
- `mode=bytes` 按原始字节读，返回 `base64`、`bytes`、`returned_bytes`、`offset`、`next_offset`、`truncated`、`sha256`、`sha256_scope`，单次最多 4 MiB（`max_bytes`），大文件用 `offset` 分块；二进制写仍走 `workspace.batch action=write`（base64、确认门、临时文件 rename）。
- 主对话 LLM 调 `workspace.batch` 写可解码 UTF-8 文本、或对文本文件做 `copy/move/delete` 时，先进入会话暂存（`staged=true`），应用前项目文件不变；目标现有内容为二进制、payload 非 UTF-8、或 `action=mkdir` 时仍直接写盘。命中暂存路径时返回 `staged_conflict`；团队/子代理写入由团队审批门控制，批准后直接落盘。

### 5.5 搜索（G2 已实现）

```text
workspace.search {
  query, mode: text|regex|symbol,
  case_sensitive, include: glob[], exclude: glob[],
  max_results, context_lines, cursor
}
→ matches[] {path, line, column, preview, before?, after?},
  truncated, next_cursor, scanned_files, scanned_dirs,
  skipped_large, skipped_non_text
```

- 默认排除 `.git/`、`.godot/`、`dist/`、`node_modules/`、`__pycache__/`、`.venv/`；
  不跟随符号链接；
- 单文件上限 1 MiB，最多扫描 4000 个文件；`max_results` 1–500，`context_lines` 0–3；
- 正则 query 最长 256 字符，拒绝嵌套量词、反向引用和递归模式；
  `symbol` 只接受合法标识符，匹配 GDScript 声明关键字后的符号名；
- `cursor` 是已跳过的匹配数，`next_cursor = cursor + matches.size()`；
  没有索引缓存，每页重新遍历；超过文件上限后翻页不能越过该上限；
- 搜索结果只回必要上下文，不回整文件；`preview` 截断到 240 字符。

长期仍需要索引缓存（mtime + size 为键，增量失效）与完整 `**` glob；
当前实现是**无索引的正确性优先版本**，不作为大项目性能结论。

### 5.6 CodeService 符号索引（G2 已实现）

```text
workspace.symbols {
  paths: string[], include: glob[], exclude: glob[],
  query, kinds: script|class|function|variable|signal|constant|enum|enum_value[],
  max_results, cursor
}
→ symbols[] {path, name, kind, container, line, column, end_line, preview},
  scanned_files, parsed_files, cached_files, parse_error_count,
  skipped_large, skipped_decode, skipped_missing, scan_truncated,
  count, matched, truncated, next_cursor, scanned_dirs
```

- 只读工具，`workspace.read` 能力位，T1；不执行脚本、不跑 `GDScriptAnalyzer`；
- 只扫描 `.gd`，用 `GDScriptParser::parse` 取 AST，提取脚本自身、顶层
  `class_name`、嵌套 `class`、`func`、`var`、`signal`、`const`、`enum`、`enum_value`；
- `container` 用点号链：顶层 `G2Symbols`，嵌套类 `G2Symbols.Inner`，枚举值
  `G2Symbols.State`；`line`/`column`/`end_line` 都是 1-based；
- `paths=[]` 表示整个项目；目录参数按目录遍历；只接受 `res://` 或裸相对路径，
  `user://` 返回 `path_denied`；默认排除 `.git`、`.godot`、`dist`、
  `node_modules`、`__pycache__`、`.venv` 与符号链接；
- 单文件 1 MiB；单次最多 2000 个文件、256 个路径；`max_results` 1–1000；
- 以 `mtime + size` 做内存缓存：命中时 `cached_files` 增加、`parsed_files=0`；
  直接写文件（不经过 `workspace.apply_patch`）也会触发重新解析；缓存不落盘；
- 解析失败的文件跳过并计入 `parse_error_count`，不返回部分符号；诊断仍由
  `workspace.diagnostics` 负责。

### 5.7 统一 Diff 与 patch

G0 的详细参数见 [01-g0-contracts.md](01-g0-contracts.md) §3.2。长期规则：

1. 只接受标准 unified diff；路径去 `a/`/`b/` 前缀后再过沙箱；
2. 每个文件先读基线，计算 `sha256`，与调用方给的 `base_hashes` 比对；
3. 先在内存生成完整结果并校验 hunk 行数；不边解析边写；
4. 所有目标写临时文件并 `FileAccess::flush()`；Godot 4.8 的 `FileAccess` 没有通用 `fsync()`，G0 不做 fsync（持久化加固留到后续阶段），全部成功后再原子替换；
5. 失败用事务备份恢复；备份放 `.godot/agent/backup/<txn>/`，成功后按策略清理；
6. 同一 patch 第二次应用：目标已是新内容 → `already_applied`；既非旧也非新 → `conflict`；
7. 不做“模糊匹配”；上下文不匹配就失败，让模型重读后重生成。

### 5.8 诊断

- 使用引擎 GDScript 解析器 + 分析器（`GDScriptParser` + `GDScriptAnalyzer`），不执行 `_init`/`_ready`；
- 返回 1-based 行列、severity、稳定 code、message；
- 解析失败也返回结构化 `parse_error`，不只回一段字符串；
- 单文件上限 4 MiB；空路径且无活动场景 → 空结果 + `reason`。

### 5.9 Git 检查点（G2）

```text
git.checkpoint { message, paths[]? }
→ { checkpoint_id, commit, files[], created_at, created }

git.restore { checkpoint_id, paths[]?, force? }
→ { checkpoint_id, applied, restored[], conflicts[], forced }
```

`dry_run` 是 `tools.call` 的信封参数，不在工具 `args` 里；两个工具都声明
`dry_run=true`。`git.restore` 声明 `requires_confirmation=true`，`force` 走确认门。

1. 检查点不 `git add`、不 `git stash`，也不移动 `HEAD` / 当前分支 / 用户 index；
2. 在 `.godot/agent/git-tmp/<id>` 建临时仓库，`objects/info/alternates` 指向真实
   `.git/objects`，`read-tree HEAD` 填基线树；
3. 只对 agent 经 `workspace.apply_patch` 改过的路径做
   `hash-object -w --no-filters` + `update-index --cacheinfo`，再 `write-tree`；
4. `commit-tree` 的父提交是当前 `HEAD`，提交信息带 `[agent]` 前缀；`fetch` 回真实
   仓库后写 `refs/agent/checkpoints/<id>`，元数据写
   `.godot/agent/checkpoints/<id>.json`，最后删除临时目录；
5. 恢复逐路径比较当前内容与检查点 blob：检查点有文件但当前缺失/内容不同，或
   检查点没有文件但当前存在，都算冲突；未 `force` 时整批 `conflict` 不写盘；
6. `force` 写失败按已写路径逆序回滚；没有 Git 仓库/项目根不是仓库根/无 `HEAD`
   返回 `unsupported`，不自动 `git init`；`GIT_EXECUTABLE` 优先，否则用 `git`。

### 5.10 验收

- patch 1 MB 文本 ≤30 ms（不含磁盘 flush；G0 无通用 fsync）；
- 冲突测试：外部改一个字节 → 整批不写；
- dry-run 不产生 `.godot/agent/backup`；
- 诊断覆盖 clean/error/warning/missing/路径越界/非 UTF-8 等 10 项，行列准确；
- 符号索引覆盖脚本/类/信号/枚举/常量/变量/嵌套类/函数，含过滤、查询、分页与缓存失效；
- Git 检查点不改变用户已有暂存内容，提交只含 agent 改过的路径。

---

## 6. 场景职能

### 6.1 负责

- 查询当前编辑场景或指定 `.tscn` 的节点树；
- 创建/删除/重挂节点、改属性、连信号、组、实例化、保存（G3）；
- 逻辑路径、句柄租约、UndoRedo 事务；
- 场景快照与增量失效。

### 6.2 不负责

- 不运行游戏（§9）；
- 不创建资源文件（§7）；
- 不直接改磁盘 `.tscn` 文本（走保存/场景 API）。

### 6.3 路径与句柄

- 对外一律逻辑路径：`/root/Main/Player`；不带 `@EditorNode@...`；
- 节点句柄是整数租约，绑定 `ObjectID` + 当前场景根 `ObjectID`，不持有节点强引用；
  节点删除、父子树删除、场景切换/重载后失效；
- 最后一个会话租约释放后条目删除并记墓碑；旧句柄返回 `stale_handle`，
  从未签发过的句柄返回 `not_found` + `data.reason=unknown_handle`；
- 句柄不持久化，不跨会话复用；同一会话对同一节点复用同一句柄；句柄上限 4096，
  已用预生成 4200 节点场景跨 A/B/C 三子树累计验证，超限返回 `too_large` + `limit=4096`；
- 查询默认不带句柄；`include_handles=true` 时给返回的每个节点发 `handle`。
  写操作优先用逻辑路径，批量时可用句柄减少重复解析；
- 场景版本 token 由 `AgentHost` 按当前场景对应的 `UndoRedo` 历史隔离维护，是单调计数；
  `scene.query` 只在当前编辑场景返回 `scene_version`，`scene.mutate` 的 `base_version`
  必须与当前 token 相等才继续，否则返回 `conflict` + `scene_version_mismatch`。
  token 不持久化；该历史对象的提交/undo/redo 会使其增长，其它场景的编辑不会。

### 6.4 查询

G0 参数见 01 §3.4。长期规则：

- `scene_path` 给出时只读加载 PackedScene，用 `PackedScene::get_state()` 遍历，不实例化、
  不执行脚本、不切换编辑器当前场景；需要实例化才能拿到的运行期状态不属于查询；
- `scene_path` 为空时只在编辑器进程读取当前编辑场景；游戏进程返回 `unsupported`，
  不调用 `EditorInterface`；
- 属性序列化安全：基础类型原样，数学类型转数组/字符串，Object 只回类型 + 路径；
- `include_handles=true` 只对当前编辑场景生效；PackedScene 查询不实例化，不能发节点句柄；
- 节点上限 2000，分页；不静默截断；
- 当前编辑场景快照返回顶层 `scene_version`（正整数）；PackedScene 查询不返回版本；
- 调用方可把上次 `scene_version` 作为 `scene.mutate` 的 `base_version`，避免基于过期快照写入。

### 6.5 修改（G3）

```text
scene.mutate {
  scene_path?,
  base_version?,
  operations: [
    {op:"create", parent? | parent_handle?, type | scene_path, name | (count + name_prefix), properties?, groups?},
    {op:"delete", node? | handle?},
    {op:"reparent", node? | handle?, parent? | parent_handle?, index?},
    {op:"set", node? | handle?, properties},
    {op:"group", node? | handle?, add?: [string], remove?: [string]},
    {op:"connect", node? | handle?, signal, target? | target_handle?, method, persistent?}
  ],
  dry_run, confirm
}
→ { applied, undo_seq, scene_version, steps[], warnings[], removed?, removed_subtree? }
```

G3a 已落地以上操作、`scene.open` / `scene.save`、节点句柄租约、按 `UndoRedo` 历史
隔离的 `base_version` 乐观并发校验、信号连接与参数签名校验、节点组与场景实例化；
`create` 的 `type` 与 `scene_path` 必须恰好一个。批量 delete 超过阈值（2 个 delete
操作或 10 个节点）时返回 `confirmation_required`，由 host 签发一次性 `confirm_token`，
携带后重试才提交。`resource.import_settings action=import` 单任务达到 8 条路径时同样走动态确认门
（`reason=bulk_import`）。
G3b 已补 `OBJECT` 属性值：接受 `{"handle": N}`，`null` 清空；资源句柄必须属于当前会话且通过
`PROPERTY_HINT_RESOURCE_TYPE` 的类型校验，否则返回 `invalid_params`。

节点句柄规则：

- `scene.query` 带 `include_handles=true` 返回的 `handle` 可替代路径；
- 每个节点引用（`node` / `parent`）只能给路径或句柄之一，给两个返回 `invalid_params`；
- 曾签发但已失效的句柄返回独立错误码 `stale_handle`，`data.reason=stale_handle`；
- 从未签发或属于其他会话的句柄返回 `not_found`，`data.reason=unknown_handle`；
- 删除父节点后，整棵子树的句柄都失效；undo 恢复节点也不会复活旧句柄，需重新查询；
- `base_version` 与当前 `scene_version` 不等返回 `conflict` + `scene_version_mismatch`，
  不修改场景；传 `0` 或负数返回 `invalid_params`；`dry_run` 返回当前版本但不改变它；
  版本按当前场景对应的 `UndoRedo` 历史隔离，切场景/切回不会串版本；
- `connect` 校验源信号与目标方法存在，并校验参数个数、默认参数、Variant 类型与
  Object 继承关系；重复连接返回 `conflict` + `already_connected`；
  `persistent` 默认 true，连接/断开进 Undo，保存场景时保留持久连接。

规则：

- 一个 `mutate` 是一个 `UndoRedo` action；批量内失败整体不提交；
- 先校验所有操作（类型、属性、父子环、重名、操作路径重叠），再创建 action；
- `dry_run` 返回逐步计划，不建 action、不改节点；`undo_seq` 为 0；
- 属性值按目标类型收敛（基础类型、`Vector2/3`、`Color` 等）；不兼容返回 `invalid_params` 带 `property/expected/got`；
- 删除含子树要报告 `removed`（删除操作数）与 `removed_subtree`（被删子树总节点数，含被删节点本身）；
- 重名自动加序号并在 `warnings` 说明，不静默改名；
- 首版只允许当前编辑场景；`scene_path` 若给出必须等于当前场景路径；
- `create` 的 `type` 与 `scene_path` 恰好一个；`scene_path` 只接受 `res://` 下
  `.tscn/.scn`，实例根 owner 指向当前场景根，内部子节点保持原子场景 owner；
- `create` 的紧凑形式用 `count:1..256 + name_prefix` 代替 `name`，展开为
  `name_prefix + 1..count`；展开后总操作数仍不得超过 256，超出返回 `too_large`
  且不产生部分修改；展开项仍走同一 create 校验、属性转换和单 action Undo；
- `count` 只对 `create` 有效，必须是整数；有 `count` 时不得同时给 `name`；
- 组名 strip 后必须非空，同一数组不得重复，同一操作不能既加又删；
  加已存在组/删不存在组是幂等 no-op 并给 warning；组与同批 delete 冲突整批拒绝；
- 批量 delete 达到 2 个 delete 操作或 10 个节点时，非 dry-run 且未确认返回
  `confirmation_required`，host 按 session+tool+args 摘要签发一次性 `confirm_token`；
- 同一批内不允许对同一节点或其祖先/后代同时操作，也不允许 create 后立即引用新节点；
- `undo_seq` 当前是模块内单调计数器，不是 `EditorUndoRedoManager` 的 history/action id。

### 6.6 新建/打开/保存

> `scene.create` / `scene.open` / `scene.save` 已是产品工具（`scene.create` 为 G94）；规则如下。

- `scene.create` 从零建 `.tscn/.scn`：`root_type` 必须是可实例化的 `Node` 派生类；`root_name` 空时取文件名 basename，显式传入被清洗时拒绝；目标已打开、当前编辑或有未保存改动返回 `conflict(scene_is_open)`；已存在需 `overwrite=true` 并走动态确认门；父目录必须已存在；
- `scene.open` 只打开 `.tscn`/`.scn`；不打开任意文本；`reload=true` 遇到未保存修改返回 `conflict`；
- 保存前检查未保存修改/只读文件/路径沙箱；目标已存在且非当前路径时必须 `overwrite=true`；
- 保存失败恢复目标原字节；新目标失败时删除半成品，不写半截；
- 保存后刷新 `EditorFileSystem` 并失效读取缓存，但不依赖 headless 自动扫描。

### 6.7 动画数据编辑（G14）

> `animation.query` / `animation.mutate` 是产品工具；只处理 `AnimationPlayer` 的动画数据，不负责播放控制。

- `animation` 参数接受 `library/name` 或裸 `name`；裸名表示默认库（库名为空）；
- `animation.query` 返回动画列表、当前播放状态、指定动画的轨道与关键帧；限额 256 动画 / 512 轨道 / 每轨 512 关键帧 / 总关键帧 4096，超出置 `truncated`；
- `animation.mutate` 的操作是 `create/set/track.add/track.update/track.remove/key.insert/key.update/key.remove/delete`，整批一个 `UndoRedo` action；`create` 必须是第一条，`delete` 必须是唯一操作；
- 编辑实现为复制 before/after 两份 `Animation` 后替换 library 条目，不原地改 live `Animation`；目标库不存在时 create 先建库，delete 用 remove 后 undo 加回；
- position/scale 值用 `[x,y,z]`，rotation 用 `[x,y,z,w]`，blend_shape 用数字，method 用 `{method,args}`，bezier 用 `value + in_handle/out_handle` 或 5 元素数组，animation 轨道用 `{animation}`；
- audio 轨道：`track.add type=audio` 可省略/空 `path`，`use_blend` 仅 audio；key 用 `{stream, start_offset, end_offset}`，`stream` 必须是 `res://`/`user://` 且可加载为 `AudioStream`，两个 offset 非负且 `end_offset` 为 0 或 `>= start_offset`；查询返回 `value.stream` / `value.stream_type` / offsets 与 track `use_blend`；
- 只允许编辑器进程；单次最多 256 operation、每 operation 最多 512 key；dry-run 完整校验但不写 live 数据。

### 6.7.1 AnimationTree（G25）

> `animation.tree_query` / `animation.tree` 是产品工具；只处理编辑器场景里的 `AnimationTree`，不负责状态机图结构编辑（图编辑见 6.7.2 的 `animation.tree_graph`）。

- `animation.tree_query` 接受 `node`（必填逻辑路径）与 `include_parameters`（默认 false）；节点必须是 `AnimationTree`，否则 `invalid_params`；根不是 `AnimationNodeStateMachine` 时只返回 `root_type`，不返回状态机快照；
- 状态机快照返回 `states`（最多 128）、`transitions`（最多 256）、`state_machine_type`、`allow_transition_to_self`、`reset_ends`、`graph_offset`；transition 的 `switch_mode`/`advance_mode` 用可读字符串，`advance_condition` 的实际参数名是 `parameters/conditions/<name>`；
- `playback` 返回 `current/playing/is_end/fading_from/current_position/current_length/fading_*/travel_path`；`include_parameters=true` 只返回可写 bool/int/float/string/StringName 参数，最多 128 项，超出置 `parameters_truncated`；
- `animation.tree` 的 `action=set` 至少给 `active` 或非空 `parameters`；参数名可写完整 `parameters/...`，也可在唯一匹配时写 `conditions/go` 或 `go`；按目标 `PropertyInfo` 做类型/范围校验，写入后逐项回读，失败恢复旧值并回滚 active；
- `action=start/travel` 需要 `state`，`start` 支持 `reset`、`travel` 支持 `reset_on_teleport`，目标状态不存在返回 `not_found` + `available`；控制前树必须 `active=true`，否则 `precondition_failed`；
- `start/travel/next/stop` 调用 playback 后立即 `advance(0.0)`，同一响应回读新状态；运行态控制不写 `UndoRedo`、不改 `scene_version`；`dry_run` 不写参数、不改 active、不调用 playback；
- 不递归嵌套/组状态机，不处理非 primitive 参数；state/transition 图编辑见 6.7.2；audio 轨道 key 见 6.7.3；播放中编辑保持仍属后续。

### 6.7.2 AnimationTree 图编辑（G26）

> `animation.tree_graph` 是产品工具；只编辑根 `AnimationNodeStateMachine` 的 state/transition，不递归嵌套/组状态机。

- `animation.tree_graph` 接受 `node`（必填逻辑路径）与 `action`（必填）：`state.add` / `state.remove` / `state.set` / `transition.add` / `transition.remove` / `transition.set`；
- `state.add`：`state` 必填；拒绝重复状态（`conflict` + `available`）与保留节点 `Start`/`End`（`invalid_params`）；`position` 必须是 `[x,y]`；提供 `animation` 时必须是目标 `AnimationPlayer` 中存在的动画名，否则 `not_found` + `available`；
- `state.remove`：删除状态及其相关 transition；不存在返回 `not_found` + `available`；`state.set` 至少给 `position` 或 `animation`，状态必须是 `AnimationNodeAnimation`；`state.set` 只写动画名，不校验存在性；
- `transition.add`：`from`/`to` 必填且必须存在；`switch_mode` 限 `immediate/sync/at_end`，`advance_mode` 限 `disabled/enabled/auto`；`advance_condition`、`advance_expression`、`xfade_ms`、`priority`、`reset`、`break_loop_at_end` 可选，未给字段用 Godot 默认值；
- `transition.remove` / `transition.set`：`index` 必填，越界返回 `invalid_params` + `transition_count`；`transition.set` 至少给一个 transition 字段；可选 `from` / `to` 换端点，两者必须同时给、端点必须存在、重复端点返回 `conflict`，换端点保留过渡对象字段与原索引；
- `xfade_ms` 是整数毫秒，写入 `xfade_time` 时除以 1000；`animation.tree_query` 仍返回秒；
- 所有修改先在 `duplicate(true)` 的状态机副本上完成；真实写入用 `EditorUndoRedoManager` 的 `set_tree_root` + `set_active` 组成一个 `Agent: animation.tree_graph` action，`undo_recorded=true`、`undo_seq` 返回、`scene_version` 增长；`dry_run` 返回 `would_change=true` 与拟议快照，不碰真实树；
- 不保证播放中编辑的 playback 位置；根状态机被副本替换，`active` 保留，但当前状态/进度不承诺原样保持；不处理非 primitive 参数与嵌套/组状态机；audio 轨道 key 见 6.7.3。

### 6.7.3 animation audio 轨道关键帧（G27）

> 不新增工具；在 `animation.query` / `animation.mutate` 上补 audio 轨道与 key，复用整批 `UndoRedo`、`dry_run` 与保存重开。

- `track.add type=audio` 允许省略/空 `path`；其他类型仍要求非空 path；`use_blend` 只允许 audio 轨道，省略时保持 Godot 默认；
- audio key 的 `value` 为 `{stream, start_offset, end_offset}`；`stream` 必须是 `res://`/`user://` 且 `ResourceLoader` 能加载为 `AudioStream`；offsets 非负，`end_offset > 0` 时必须 `>= start_offset`；
- `key.insert` 可把字段放 key 顶层；`key.update` 放 `value` 对象里（也接受顶层字段）；`track.update` 对 audio 可清空 path，`use_blend` 同样仅 audio；
- `animation.query` 的 audio 轨道返回 `use_blend`，audio key 返回 `value.stream`、`value.stream_type`、`value.start_offset`、`value.end_offset`；
- 缺失/非 AudioStream/负数 offset/反向 offset 均返回 `invalid_params`，`data.reason` 说明原因；非 audio 轨道使用 `use_blend` 同样 `invalid_params`。

### 6.8 TileMap / GridMap 单元编辑（G15/G31/G33/G41/G42/G44）

> `tilemap.query` / `tilemap.mutate` / `gridmap.query` / `gridmap.mutate` 是产品工具；只处理编辑器场景里已有的 TileMapLayer / TileMap / GridMap 节点，不创建节点或资源。

- `tilemap.query` 接受 `node`、`layer`（默认 0）、`rect: [x,y,w,h]`、`limit`（默认 512，最大 4096）、`include_tileset`；TileMapLayer 只接受 `layer=0`，legacy TileMap 校验层范围；
- 返回 used cells 的 `x/y/source_id/atlas/alternative_tile`、`layers_count`、`layer_name`、TileSet 摘要（`tile_size/tile_shape/tile_layout/source_count/sources[].tiles`）与 `scene_version`；列表截断置 `truncated` 并给 warning；
- `tilemap.mutate` / `gridmap.mutate` 的 `node` 可选，另接受 `nodes`（1–16 个逻辑路径）；提供 `nodes` 时同一组 operation 依次应用到每个目标，全部目标先校验，任一失败不写入；整批仍是一个 `UndoRedo` action。G44 另接受 `targets`（1–16 个 `{node, operations, layer?}`），每个节点带自己的 operations；`targets` 与 `node`/`nodes`/`operations` 互斥，重复节点拒绝，全部目标先校验，任一失败不写。
- `tilemap.mutate` 的 operation 是 `cell.set` / `cell.erase` / `cells.fill` / `cells.random_fill` / `cells.terrain_connect` / `cells.terrain_path` / `layer.clear`；`cells.terrain_*` 必须在本次调用中单独出现，用 `terrain_set`/`terrain`/`ignore_empty_terrains` 与 `cells`/`path` 在节点副本上模拟引擎自动选块，再把逐格 diff 作为一个 `UndoRedo` action 提交；每个 operation 可带 `layer`（legacy TileMap 多层，未写时用顶层 `layer`，默认 0），越界层整批拒绝；`source_id=-1` 表示清空，`source_id>=0` 必须带非负 `atlas`；`cells.random_fill` 用 `rect` + `tiles` 池 + `probability`（0..1）+ `seed` 做确定性随机铺格，`tiles` 支持 `alternative_tile` 与 `source_id=-1` 随机擦除；整批一个 `UndoRedo` action；
- `gridmap.query` 接受 `node`、`min/max`（同时给才生效）、`item`（-1 表示不过滤）、`limit`、`include_library`；返回 used cells 的 `x/y/z/item/orientation`、`cell_size`、`octant_size`、MeshLibrary 摘要与 `scene_version`；
- `gridmap.mutate` 的 operation 是 `cell.set` / `cell.erase` / `cells.fill` / `cells.random_fill` / `cells.clear`；`item=-1` 表示清空，`orientation` 限 0..23；`cells.random_fill` 用 `min`/`max` 闭区间 + `items` 池 + `probability`（0..1）+ `seed` 做确定性随机铺格，`items` 支持 `orientation` 与 `item=-1` 随机擦除，返回额外带 `cells_skipped`；整批一个 `UndoRedo` action；
- 单次最多 256 个 operation、4096 个变更格；`cells.fill` 面积/体积上限 4096；`cells.random_fill` 的面积/体积同样上限 4096；`layer.clear` / `cells.clear` 的 used cell 上限 4096；
- 写入前校验 TileSet source/atlas 与 MeshLibrary item 真实存在；`base_version` 不匹配返回 `conflict`；`dry_run` 做完整校验但不建 action；
- 只允许编辑器进程；不提供自动图块/地形；TileMap 与 GridMap 的随机填充已分别由 G31/G33 补上；legacy TileMap 多层跨层批量已由 G35 补上；跨 1–16 个 `TileMapLayer` / `GridMap` 节点的同参数批量已由 G41 补上；地形自动铺设已由 G42 补上；逐节点不同参数已由 G44 的 `targets` 补上；跨场景批量仍未提供。

### 6.9 音频总线、效果器与播放（G16/G28/G29）

> `audio.query` / `audio.mutate` / `audio.playback` 是产品工具；运行态总线与效果器走批量模型，`audio.query` 的 `action=save|load` 负责布局文件与确认门，播放器控制走单个 `action` 入口。

- `audio.query` 返回 `bus_count`、`buses[]`（`index/name/volume_db/mute/solo/bypass/send/effect_count/effects[]`）与 `default_layout`；`include_effects=false` 时省略效果器数组；每条总线最多返回 256 个效果器，超出置 `effects_truncated` 并给 warning；`include_players=true` 时额外返回编辑场景内最多 128 个 `AudioStreamPlayer` / `2D` / `3D` 快照（`node/class/stream/stream_type/stream_length/playing/paused/position/position_ms/volume_db/pitch_scale/bus`），超出置 `players_truncated`；
- `audio.mutate` 的 operation 是 `bus.set` / `bus.create` / `bus.delete` / `effect.add` / `effect.remove` / `effect.set` / `effect.move`；单次最多 64 条；
- `bus.set` 至少给 `volume_db`（-80..24）/`mute`/`solo`/`bypass` 之一；`bus.create` 名称 1..64 字符且唯一，总线总数上限 255；`bus.delete` 拒绝 Master；`effect.add` 的 `type` 必须是可实例化 `AudioEffect` 子类，每条总线上限 256 个效果器；
- `effect.move` 必填 `bus`、`effect`、`to`；`to` 是移除后的最终下标，`to == effect` 为 no-op；移动保留效果器 `enabled` 状态；`AudioServer` 没有 `move_bus_effect`，实现为先 remove 再 `add_bus_effect(bus, effect, to)` 后还原 `enabled`；
- 整批先在影子模型上按顺序校验，任一条失败整批不写 live `AudioServer`；`dry_run` 只改模型；真写前 `generate_bus_layout()` 取快照，中途失败 `set_bus_layout(snapshot)` 回滚；
- 运行态音频改动不进 `UndoRedo`，返回 `undo_recorded=false`；
- `audio.query` 的 `action=save|load` 支持 `save` / `load`，路径限 `.tres` / `.res` 沙箱；`save` 用 `generate_bus_layout()` + `ResourceSaver::save`，`set_default=true` 写 `ProjectSettings` 的 `audio/buses/default_bus_layout`；`load` 用 `ResourceLoader` + `set_bus_layout`，替换整个运行时总线表，未确认返回 `confirmation_required`；
- `audio.query` 的布局分支只允许编辑器进程；`dry_run` 不写文件、不替换总线。

### 6.9.1 音频播放控制（G28）

> `audio.playback` 是 T2、editor-only 工具；一次只控制一个播放器，不写 `UndoRedo`。

- `node` 是编辑场景内的逻辑路径，必须是 `AudioStreamPlayer` / `AudioStreamPlayer2D` / `AudioStreamPlayer3D`；
- `action` 为 `play` / `seek` / `stop`；`position_ms` 为 0..86400000 的整数，`play` 省略时从 0 开始，`seek` 必须显式给；
- `play` / `seek` 要求播放器已挂 `AudioStream`；`seek` 不要求正在播放；
- 成功返回动作后的快照、`action`、`applied=true`、`changed=true`、`requested_position_ms` 与 `undo_recorded=false`；
- `dry_run` 返回动作前快照与 `would_play` / `would_seek` / `would_stop`，不改播放状态；
- 播放是运行时预览，不写 `UndoRedo`、不改 `scene_version`；不保证播放中编辑保持。
- headless / Dummy 音频驱动下 `position` 可能不推进；测试只验证状态转换与请求位置回显，真实起播偏移需在有音频设备时复验。

### 6.10 材质与 ShaderMaterial 参数（G17）

> `material.query` / `material.mutate` 是产品工具；只处理 `Material` 及其子类，不负责材质导入、贴图导入设置与预览渲染。

- `material.query` 接受 `path` 或 `handle` 恰好一个；`properties` 可指定属性名（支持点号深层路径与 ShaderMaterial 短 uniform 名）；`include_properties` / `include_shader_parameters` 默认 true；
- 返回 `handle/path/type/revision/handle_count/properties`；`ShaderMaterial` 额外返回 `shader`（path/type）与 `shader_parameters[]`（`name/type/hint/hint_string/value`）；属性/参数最多 256 条，超出置 `truncated` 并给 warning；
- 路径加载走 `ResourceLoader` + `ResourceStore` 句柄租约；非 Material 返回 `invalid_params`（`data.expected="Material"`、`data.got=<class>`），路径不存在 `not_found`，路径逃逸 `path_denied`；
- `material.mutate` 的 `action=create`：`type` 必须是可实例化 `Material` 子类；可选 `shader`（仅 `ShaderMaterial`）、`properties`、`path/save_path`、`save`（默认 false）、`overwrite`（默认 false）；成功返回 handle；保存到已存在路径必须 `overwrite=true`，保存到当前已租约路径复用并替换句柄；
- `material.mutate` 的 `action=apply`：目标 `path`/`handle` 二选一；`operations` 必填、最多 64；支持 `set`（`property/value`，点号深层路径与 shader 短参数名）、`texture`（`property/texture` 路径，空串清除）、`shader`（仅 `ShaderMaterial`，shader 路径或空串清除）；
- `apply` 先在 `material->duplicate(true)` 影子材质上整批校验；`dry_run` 只改影子；真写在 live 上用 journal 记录旧值，失败回滚；保存失败也回滚；成功 `bump_revision`；
- 禁止改 `resource_path` / `resource_scene_unique_id` 这类身份属性；`operations` 空数组或超过 64 条、属性不存在、类型不匹配、texture/shader 路径缺失都整批拒绝；
- 保存只允许 `.tres` / `.res`；`save=true` 走动态确认门（`material.mutate create save` / `material.mutate apply save`），未确认返回 `confirmation_required` 且不改 live；
- 材质改动不进 `UndoRedo`，返回 `undo_recorded=false`；只保证单批失败 journal 回滚。

### 6.10.1 Image / Texture 像素编辑（G87）

> `image.mutate` 是 T2、`resource.write`、`dry_run=true`、主线程工具；编辑会话内 `Image` 或从沙箱图片路径加载，不替代 `resource.import_settings action=import`。

- `action=create`：`width/height` 1..4096，总像素不超过 16,777,216；`format` 限 `l8/la8/r8/rg8/rgb8/rgba8/rgba4444/rgb565/rf/rgf/rgbf/rgbaf/rh/rgh/rgbh/rgbah/rgbe9995`；`mipmaps` 默认 false；`color` 为填充色；`data_base64` 必须与目标格式的原始字节数一致；返回新资源句柄。
- `action=load`：`path` 必须是沙箱内受支持的图片文件（PNG/JPG/WebP/TGA/BMP/SVG 等按 Godot `Image::load` 能力），加载后发会话句柄。
- `action=get`：返回 `width/height/format/format_id/mipmaps/compressed/used_rect/data_bytes/revision`；`region` 为 `{x,y,width,height}`，最多返回 4096 个像素的 `{x,y,color:{hex,rgba}}`；`include_data=true` 返回原始字节 base64、`data_bytes` 与 SHA-256，单次最多 4 MiB。
- `action=set_pixels`：`pixels` 最多 4096 个 `{x,y,color}`；颜色接受 `#RRGGBB[AA]`、`[r,g,b(,a)]`、`{r,g,b,a}`；坐标越界或未知颜色格式整批拒绝；`dry_run` 只校验不写。
- `action=fill` 整图填充，`fill_rect` 用 `rect={x,y,width,height}` 填矩形；矩形必须完全在图内。
- `action=stroke`：`points` 2..256 个 `[x,y]`/`{x,y}`，`color` 必需，`thickness` 1..128（默认 2），`closed` 可选；一次 stroke 是一条 undo 记录。
- `action=shape`：`shape=line|rect|ellipse|polygon`；line/polygon 用 `points`，rect/ellipse 用 `rect`；`fill=true` 时 `color` 为填充色、`stroke_width` 0..128 控制描边、`stroke_color` 默认同 `color`；`fill=false` 时 `color` 为描边色。
- `action=preview`：`max_size` 64..1024（默认 512），返回 `preview={base64,mime,format,width,height,bytes}` 与 `preview_mime=image/png`；这是 LLM 视觉链路识别的图片载荷，不是原始像素副本。
- `action=stroke|shape|undo|redo` 默认返回 `preview`（`include_preview=false` 可关）；`undo`/`redo` 只回滚/重放 canvas 历史，历史保存在 Image 的 `agent_canvas_undo/redo` 元数据中，最多 12 步；`set_pixels/fill/fill_rect/resize/flip/convert` 仍不写该历史。
- `action=resize` 接受 `width/height` 1..4096，`interpolation=nearest/bilinear/cubic/trilinear/lanczos`（默认 bilinear）；`action=flip` 的 `axis=x|y|xy`；`action=convert` 只允许未压缩格式互转；`action=mipmaps` 生成 mipmap。
- `action=texture` 从当前 Image 创建 `ImageTexture`，返回新的独立资源句柄；不改变 Image 句柄。
- `action=save` 只接受 `handle`，输出 `path` 限 `.png/.jpg/.jpeg/.webp`；目标已存在必须 `overwrite=true`，未确认返回 `confirmation_required`，确认后 PNG 用 `save_png`、JPG/WebP 固定质量 0.85；保存图片不写入 `ResourceStore` 的导入路径索引，避免与 `CompressedTexture2D` 路径冲突。
- 压缩格式（DXT/ETC/ASTC 等）拒绝逐像素编辑，返回 `invalid_params`；所有像素/矩形/数据量上限在写入前校验，超限整批拒绝。`stroke/shape/undo/redo` 走 Image 内部画布历史并返回 `undo_recorded=true`（最多 12 步）；`set_pixels/fill/fill_rect/resize/flip/convert` 仍不写 `UndoRedo`，返回 `undo_recorded=false`。

### 6.10.2 ArrayMesh 表面编辑（G87）

> `mesh.mutate` 是 T2、`resource.write`、`dry_run=true`、主线程工具；编辑会话内 `ArrayMesh` 或 `.res/.tres` 资源，不替代 `resource.import_settings action=import`。

- `action=create` 创建空 `ArrayMesh` 并返回句柄；`action=load` 只接受 `.res/.tres` 且资源类型必须是 `ArrayMesh`。
- `action=get` 返回 `surface_count` 与每个 surface 的 `index/primitive/name/vertex_count/index_count/format/material_handle`；`include_arrays=true` 返回简化数组快照，单次最多 4096 项。
- `action=add_surface`：`primitive=points/lines/line_strip/triangles/triangle_strip`，默认 `triangles`；`arrays` 支持 `vertices/normals/tangents/colors/uvs/uv2s/bones/weights/indices`；顶点可用嵌套 `[[x,y,z],...]` 或扁平 `[x,y,z,...]`；法线/切线/颜色/UV/bone/weight 必须逐顶点对齐；索引必须在顶点范围内；单 surface 顶点上限 65536、索引上限 262144；`dry_run` 只校验不添加。
- `action=clear` 清空全部 surface；非 dry-run 未确认返回 `confirmation_required`，确认后执行。
- `action=trimesh_shape` 调用 `ArrayMesh::create_trimesh_shape()`，返回 `ConcavePolygonShape3D` 句柄；不修改源网格。
- `action=save` 只接受 `handle`，输出 `path` 限 `.res/.tres`；覆盖规则与确认门同上；保存成功后把路径写回该资源句柄。
- 网格 surface 编辑不写 `UndoRedo`，返回 `undo_recorded=false`；不提供单 surface 删除或材质槽设置，清空后可用 `add_surface` 重建。

### 6.10.3 分层画布 `canvas.*`（G289）

> `canvas.create/edit/export` 是 T2、`resource.write`、`dry_run=true`、主线程；`canvas.inspect` 是 T1、`resource.read`。画布是会话内 `CanvasDocument` 资源，一个句柄管理全部图层，避免每层烧一个资源句柄。

- `canvas.create`：`width/height` 1..4096、总像素不超过 16,777,216；默认 256×256、透明背景 `#00000000`；最多 16 层；`source` 可把沙箱图片按 `source_fit=stretch|contain|cover|none` 放到第二层；返回 `handle` 与状态。
- `canvas.edit action`：`stroke/shape/text/fill/flood/gradient/clear/stamp/add_layer/select_layer/set_layer/duplicate_layer/remove_layer/move_layer/merge_layer/resize/crop/rotate/flip/undo/redo`。
- `stroke`：`points` 2..256，`thickness` 1..128，`closed` 可选；`shape`：`line/rect/ellipse/polygon`，`fill=true` 用 `color` 填充、`stroke_width` 0..128 描边、`stroke_color` 默认同 `color`。
- `text`：支持中文、换行和 `max_width` 自动换行；`font_names` 默认 `Microsoft YaHei/PingFang SC/Noto Sans CJK SC/Segoe UI/Arial`；`font_size` 6..256，`font_weight` 100..900，`align=left|center|right`，`line_spacing/letter_spacing` 可调；返回 `ink_pixels`。
- `fill/gradient/clear` 作用于当前层；`flood` 用 `x/y` 种子点和 `tolerance` 0..255 做连通区域填充，返回 `filled_pixels`；`stamp` 可贴入 `source_handle` 或 `source_path`，`scale` 1..800、`opacity` 0..100、`blend=normal|multiply|screen|add|overlay`。
- 图层：`add_layer` 可带 `name/color/opacity/visible/blend`；`set_layer` 改名称/透明度/可见性/混合；`duplicate_layer` 复制并插到下方；`move_layer` 用 `to` 重排；`merge_layer` 把当前层向下合并；`remove_layer` 至少保留一层。
- 变换：`resize` 带 `width/height/anchor=top_left|center|bottom_right`；`crop` 用 `rect`；`rotate` 只接受 `turn=90|180|270`；`flip` 用 `axis=x|y|xy`。
- 历史：每次内容变更前 `push_undo`，最多 12 步；`undo/redo` 返回 `changed/undo_depth/redo_depth`；`select_layer` 不产生历史，`undo_recorded=false`。
- `canvas.inspect`：`state/history` 返回宽高、背景、活动层、图层列表、撤销/重做深度和标签；`preview` 返回 PNG base64（`max_size` 64..1024，默认 512）；`pixels` 必须给 `region`，单次最多 4096 像素。
- `canvas.export`：扁平化后导出 `.png/.jpg/.jpeg/.webp`；已存在必须 `overwrite=true`，未确认返回 `confirmation_required`；`dry_run` 只返回 `would_save` 不写盘；JPG 先转 RGB8，`quality` 1..100。
- 所有绘制在 CPU 上直接光栅化，不依赖 `SubViewport` 或渲染服务，headless 可跑；不提供选区/套索、笔刷纹理、滤镜、压感或 3D 贴图绘制。

### 6.11 日志（G18/G32）

> `logs.query` / `logs.clear` 是产品工具；只操作编辑器当前进程的日志环，不读任意文件、不进入游戏进程。

- `logs.query` 为 `editor.read` / T1 / `editor_only=true`，游戏进程不可见；游戏日志仍由 `runtime.run` 的捕获结果提供；
- 进程内 `AgentLog` 在模块初始化时安装为 Godot `Logger`，环形缓冲 2000 行、单行最多 8 KiB，溢出丢最旧并累加 `dropped`；
- 每条记录 `{seq, level, text}`；`level` 为 `info|warning|error`：普通 `print` 为 info，`push_warning` 为 warning，`push_error`/`printerr` 为 error；
- `warning`/`error` 通过 `Logger::log_error` 的结构化 `ErrorType` 分类，不用文本包含猜测；`printerr` 这类只有 `p_err=true` 的 `logv` 归为 error；
- 参数：`lines` 1..2000（默认 200）、`level`（默认 `all`，可 `info|warning|error`）、`since_seq` 0..1e9（默认 0）；
- 返回 `source="engine"`、`lines[]`、`matched`、`returned`、`truncated`、`total_lines`、`oldest_seq`、`next_seq`、`dropped`、`capacity`；
- `since_seq` 是排他游标：只返回 `seq > since_seq` 的记录，便于增量轮询；`next_seq` 是下一次应传的游标；
- 过滤后超过 `lines` 只回最新 N 条，`truncated=true`；`matched` 是过滤后的总数，不是返回数；
- 入环前移除 ANSI CSI 序列，其余 C0 控制字符折叠为空格；否则 `JSON::stringify` 会把裸 ESC 留在字符串里，外部 NDJSON 不是合法 JSON；
- `logs.clear` 为 `editor.control` / T2 / `editor_only=true` / `dry_run=true`，无业务参数；清空内存环形缓冲，不删 `user://logs/godot.log`；
- 清空**不重置** `next_seq`；清空后 `oldest_seq == next_seq`，旧 `since_seq` 游标不会重读已清空的行，新日志继续使用递增序号；
- `logs.clear` 返回 `cleared`、`cleared_count`、`oldest_seq_before`、`oldest_seq`、`next_seq`；dry-run 额外返回 `dry_run` 与 `would_clear`，且不改 live 缓冲；
- 不提供日志文件轮转、结构化 backtrace、实时订阅或多进程聚合。

### 6.12 验收

- Image/ArrayMesh 语义链路（工具可见、创建/加载、像素与网格编辑、dry-run、保存确认门、重新加载与 Trimesh 形状）34 项 0 失败（G87 已通过，见 `docs/92`）。
- 查询 1000 节点 p50 ≤5 ms / p99 ≤8 ms（热缓存；冷加载单列）；
- 批量创建 100 节点，一次 undo 全部回退（G3a 已通过）；
- dry-run 节点数与属性 sha 不变（G3a 已通过）；
- 删除父节点后子节点句柄全部 `stale_handle`，不崩溃（场景句柄租约，G3a 已通过）；
- 节点句柄在 reparent/undo 后仍指向同一节点，场景切换后失效（G3a 已通过）；
- 组创建/增删/undo/redo/保存重开一致（G3a 已通过）；
- `scene_path` 实例化可覆盖属性、保留子节点与实例边界，undo/redo 一致（G3a 已通过）；
- 批量 delete 未签名不改场景、token 单次有效、undo 后新写 action 不回收已恢复节点
  （G3a 已通过）；
- 资源对象挂到场景属性后保存并重开，引用仍有效（G3b 已用 `material_override` 通过）。
- 动画读取/批量轨道/关键帧/undo/redo/默认库/新库/保存重开 66 项（G14 已通过，见 `docs/19`）。
- AnimationTree 状态机/transition/playback 查询、参数读写、短条件名、active 门禁、start/travel/next/stop、dry-run 与 `scene_version` 不变 55 项（G25 已通过，见 `docs/30`）。
- 嵌套状态机 `machine_path/kind`、Vector2/Vector3/Color/NodePath/Array/Dictionary 参数、复制根状态机后单 action undo 17+9 项（G39 已通过，见 `docs/43`）。
- AnimationTree 根状态机 state/transition 增删改、动画名校验、transition 模式/条件/淡入/优先级、dry-run、单 action undo/redo、保存重开 65 项（G26 已通过，见 `docs/31`）。
- AnimationTree transition 换 `from`/`to` 端点、保留条件/淡入与原索引、重复端点拒绝、undo/redo 26 项（G30 已通过，见 `docs/35`）。
- animation audio 轨道创建、音频 key 插入/更新/查询、`use_blend`、undo/redo、保存重开与错误码 36 项（G27 已通过，见 `docs/32`）。
- TileMapLayer/TileMap/GridMap 查询、批量 cell 编辑、dry-run、base_version、引用校验、undo/redo、保存重开 113 项（G15 已通过，见 `docs/20`）。
- TileMap `cells.random_fill` 的 seed 确定性、概率、tile 池、随机擦除、计数、undo 与边界拒绝 35 项（G31 已通过，见 `docs/35`）。
- GridMap `cells.random_fill` 的 seed 确定性、item 池、orientation、概率、随机擦除、dry-run、undo 与边界拒绝 29 项（G33 已通过，见 `docs/37`）。
- legacy TileMap 0/1/2 三层一次 `tilemap.mutate` 混排、单 action undo/redo、dry-run 不碰 live、越界层整批拒绝 28 项（G35 已通过，见 `docs/39`）。
- 跨两个 TileMapLayer 与跨两个 GridMap 的 `nodes` 批量、整批校验、单 action undo/redo、dry-run 与 `node` 兼容 36 项（G41 已通过，见 `docs/45`）。
- TileMapLayer/legacy TileMap 的地形 connect/path、dry-run、多目标、legacy 多层、undo/redo、越界地形集与混排拒绝 34 项（G42 已通过，见 `docs/46`）。
- 逐节点不同 operations 的 TileMap/GridMap `targets` 批量、默认 layer、每节点地形、整批拒绝、单 action undo/redo 46 项（G44 已通过，见 `docs/48`）。
- 任务清理 `task.cleanup` 的 dry-run、按条数与最后更新时间保留、当前计划保护、参数校验、重启后持久与幂等 30 项（G45 已通过，见 `docs/49`）。
- BlendTree 状态的节点 add/remove/set/connect/disconnect/move、`output` 连接、dry-run、undo/redo、错误码、保存重开与 `tree_query state` 回读 47 项（G46 已通过，见 `docs/50`）。
- 任务归档 `task.cleanup archive_path` 的路径限制、dry-run、按 id 去重追加、归档失败回滚、无删除不重写与重启持久 34 项（G47 已通过，见 `docs/51`）。
- 编辑器视口截图 `editor.view screenshot` 的 3D 当前/固定视角、2D 当前视角、PNG 落盘、dry-run、headless 拒答、相机恢复与可选 `include_image` base64；headless 12 项 + 真窗口 22 项（G48 已通过，见 `docs/52`）。
- 2D 视口点击 `editor.view click` 的归一化坐标、左键 press/release 注入、选中路径回读、空画布清空、越界拒绝与未知 `space` 拒绝；headless 15 项 + 真窗口 15 项（G49 已通过，见 `docs/53`）。
- 3D 视口点击 `editor.view click space=3d` 的 `viewport_index`、归一化坐标、左键 press/release 注入、射线选中 `Node3D` 与路径回读；headless 11 项 + 真窗口 11 项（G50 已通过，见 `docs/54`）。
- 2D/3D 视口框选 `editor.view select_box` 的两个归一化角点、press/motion/release 注入、2D 世界角点、替换选择、路径回读、反向框与未知 `space` 拒绝；headless 16 项 + 真窗口 16 项（G51 已通过，见 `docs/55`）。
- 2D 视口拖拽 `editor.view drag` 的归一化起终点、press/4 步 motion/release 注入、真实位移、选择保留、`scene_version` 增加、`agent_only=false` 撤销与 3D 拒绝；headless 13 项 + 真窗口 13 项（G52 已通过，见 `docs/56`）。
- 任务归档恢复 `task.cleanup restore_path/restore_ids` 的 dry-run、选择性恢复、标题/状态保留、重复恢复跳过、缺失/重复/不存在 id、malformed JSON、与清理参数互斥、路径限制与重启持久；27 项（G53 已通过，见 `docs/57`）。
- 2D 视口缩放 `editor.view zoom` 的 `steps` 非零 -16..16、归一化锚点、滚轮注入、`zoom_before/zoom_after` 回读、正放负缩、dry-run 不动缩放、3D/零档/越界拒绝；headless 12 项 + 真窗口 12 项（G54 已通过，见 `docs/58`）。
- 3D 视口沿轴位移 `editor.view translate` 的 `axis` x/y/z、`translate_distance` 非零且 ≤1000、单选 `Node3D`、gizmo 可见、`gizmo_scale` 复算、抓取点投影、press/motion/release 注入、`before/after/delta` 回读、工具模式恢复、dry-run 不动节点、未知轴/零距离拒绝、`editor.undo(agent_only=false)` 回退；headless 17 项 + 真窗口 17 项（G55 已通过，见 `docs/59`）。
- 3D 视口沿轴缩放 `editor.view scale` 的 `axis` x/y/z、`scale_factor` 大于 0 且 ≤100 且不等于 1、单选 `Node3D`、gizmo 可见、缩放抓取球复算、`scale_factor - 1` 轴位移换算、press/motion/release 注入、`scale_before/scale_after/delta` 回读、工具模式恢复、dry-run 不动节点、未知轴/单位倍率/零倍率拒绝、`editor.undo(agent_only=false)` 回退；headless 20 项 + 真窗口 20 项（G56 已通过，见 `docs/60`）。
- 3D 沿轴旋转 `editor.view rotate` 的 `axis` x/y/z、`rotation_degrees` 非零且绝对值 ≤180、单选 `Node3D`、gizmo 可见、按 gizmo 当前轴旋转全局基、`UndoRedo Rotate`、`rotation_before/rotation_after/angle_delta` 回读、dry-run 不动节点、未知轴/零角度/超 180° 拒绝、`editor.undo(agent_only=false)` 回退；headless 22 项 + 真窗口 22 项（G57 已通过，见 `docs/61`）。
- 3D 平面位移/缩放 `editor.view translate/scale` 的 `axis=xy/xz/yz`、gizmo 平面两轴、位移对角线、局部两轴 scale、`UndoRedo Translate/Scale`、`plane/direct` 与前后值回读、dry-run 不动节点、非法平面轴拒绝、`editor.undo(agent_only=false)` 回退；headless 24 项 + 真窗口 24 项（G58 已通过，见 `docs/62`）。
- 多选 3D 变换 `editor.view translate/scale/rotate` 的 `get_top_selected_node_list()`、多选直接位移/缩放、旋转绕 gizmo `pivot`、`count/multi/nodes` 逐节点前后值、单个 `UndoRedo` 覆盖全部节点、dry-run 不动节点、单选单轴手柄路径不回归、`editor.undo(agent_only=false)` 回退；headless 26 项 + 真窗口 26 项（G59 已通过，见 `docs/63`）。
- 追加选择 `editor.view click/select_box` 的 `additive`：click 记录顶层选择 `ObjectID`，普通点击后补回仍存活节点；select_box 跳过 `clear()` 并给注入事件带 Shift；返回 `additive/retained_count`，dry-run 不改选择；2D/3D 点击与框选均验证，headless 36 项 + 真窗口 36 项（G60 已通过，见 `docs/64`）。
- 选择锁/组 `editor.view lock/unlock/group/ungroup`：按当前 2D/3D 编辑器 dock 内的快捷键按钮触发 Godot 原生选择命令，`state.selection` 回读 `path/type/locked/grouped`，已处于目标状态时短路，无选择拒绝，dry-run 不改元数据；2D `tool_mode` 补 `edit_pivot/list_select`；headless 43 项 + 真窗口 43 项（G61 已通过，见 `docs/65`）。
- 全工程重导入 `resource.import_settings action=import all=true`：递归 `EditorFileSystemDirectory`，用 `ResourceFormatImporter` 只收真正可导入的源文件（跳过 `.tscn/.log/.txt`），`limit` 1–20000 默认 2000；扫描中 `precondition_failed`，dry-run 返回 `count/would_reimport/limit_reached`，live 总是异步返回 `task_id/count/preview`，`count==0` 不登记任务，≥8 文件走确认门；headless 23 项 + 真窗口 23 项（G62 已通过，见 `docs/66`）。
- 3D `list_select` 工具模式 `editor.view tool_mode`：3D 下新增 `list_select`，按 `EditorIconManager` 的 `ListSelect` 图标在 `Node3DEditor` 子树找按钮并触发原生 `pressed`，accessibility name/tooltip 仅作回退；`supported` 补 `list_select`，`state.tool_mode_3d` 回读，dry-run 不改模式，幂等切换与恢复 `select`；headless 16 项 + 真窗口 16 项（G63 已通过，见 `docs/67`）。
- 3D deterministic drag `editor.view drag`：`gizmo=translate|rotate|scale`（默认 translate），translate 命中箭头、rotate 命中 72 采样环、scale 命中缩放手柄，16 px 阈值；命中后复用既有 translate/rotate/scale，单 action UndoRedo 与 dry-run；未命中 `precondition_failed(gizmo_not_hit)`，零角度/零缩放 `invalid_params`；`rotation_degrees`/`scale_factor` 省略时按屏幕拖拽推导，显式传入则优先；headless/真窗口各 21 项（G97 已通过，见 `docs/102`）。
- 音频总线/效果器查询、批量 create/set/delete、dry-run、原子拒绝、布局保存/加载/默认布局、确认门与路径边界 106 项（G16 已通过，见 `docs/21`）。
- 音频播放器查询、play/seek/stop、dry-run、2D/3D 分派、错误码与 `scene_version` 不变 51 项（G28 已通过，见 `docs/33`）。
- 效果器链 `effect.move` 重排、`to` 最终下标语义、`enabled` 保留、no-op、边界拒绝、批量原子性与 dry-run 27 项（G29 已通过，见 `docs/34`）。
- 材质查询、ShaderMaterial 短 uniform、点号深层路径、批量 set/texture/shader、dry-run、原子拒绝、create/apply 保存确认、同路径保存、save-as、失败回滚 112 项（G17 已通过，见 `docs/22`）。
- 日志三级别、过滤、尾部截断、序号游标、非法参数与 ANSI/控制字符清洗 31 项（G18 已通过，见 `docs/23`）。
- `logs.clear` 的清空、dry-run、`would_clear`、第二次清空、空缓冲与旧游标不重读 21 项（G32 已通过，见 `docs/36`）。

---

## 7. 资源职能

### 7.1 负责

- 查询/加载/创建/保存资源；
- 读/写实例属性、材质、纹理引用；
- 导入/重导入，异步任务状态（见 7.5）；
- 资源强引用生命周期与缓存。

### 7.2 不负责

- 不编辑场景节点（§6）；
- 不执行资源里的脚本；
- 不写源资源；导入会刷新引擎管理的 `.import` 侧车，失败时恢复调用前字节。

### 7.3 资源句柄与生命周期

G3b 已实现 `ResourceStore`：

- 对外句柄是进程内整数，按会话租约；内部持 `Ref<Resource>` 强引用，防止
  `ResourceLoader` 弱缓存失效；
- 同一路径在同一会话内复用同一实例与同一句柄；保存到新路径后句柄不变；
- 最后一个租约释放后条目删除并记墓碑；旧句柄返回 `stale_handle`，
  从未签发过的句柄返回 `not_found` + `data.reason=unknown_handle`；句柄不复用；
- 句柄上限 256；会话销毁释放该会话全部租约；Host 反初始化清空 store；
- 资源保存前检查 `resource_path` 和沙箱；内置资源不可写。

### 7.4 属性读写

- 读：按 `get_property_list()` 过滤，支持白名单，最多 256 项；
- 写：按目标属性类型收敛；`Object*` 属性走句柄解析 + `is_class()` 校验；
- `resource.mutate` 支持 `create`（实例化 Resource 子类）与 `set`（改实例属性），
  批量属性先全部校验再应用，应用失败回滚已应用项；
- 不兼容返回 `invalid_params` + `property/expected/got`；
- `null` 清空引用；`{"handle": N}` 挂资源；未知/过期/类型不符的资源句柄在属性赋值里
  返回 `invalid_params`（带 `property/expected/got`），不会静默写入；
- 材质/纹理引用必须保持强引用到保存完成；
- **边界**：`resource.mutate` 只改内存，不写盘、不进 Undo；落盘只走带确认门的
  `resource.save`；目标已存在时还必须显式 `overwrite=true`；`resource.save compress=true` 对 `.res` 写 `FLAG_COMPRESS` 压缩二进制，`.tres` 文本格式忽略该标志。
- **G230/G231 主对话暂存**：`resource.save` 对非压缩 `.tres/.tscn` 先把资源序列化到临时文件并进入会话 overlay，应用前目标文件不变，应用时才写盘并提交资源句柄的 path/revision；二进制、压缩、现有目标不可读为文本时仍直接写。`project.setting action=create` 的三份文本文件也先进入 overlay，应用时才创建目录并写盘。G231 把当前编辑场景的 `.tscn` 保存也接入 overlay：快照由 `PackedScene::pack` + `ResourceSaver` 生成，应用时才写盘并同步编辑器“已保存”状态；另存为、`.scn`、`with_preview` 和存在外部已编辑资源时仍走编辑器直接保存。

### 7.5 导入

G3b 已实现 `ResourceImportQueue` 与两个工具：

- `resource.import_settings action=import` 只接受 `res://` 内的源文件；默认 `async=true` 返回 `task_id`，
  `async=false` 才同步阻塞；`dry_run` 只返回 `would_import`，不建任务；
- `resource.import_settings action=import all=true` 不给 `paths`，递归资源树并用 `ResourceFormatImporter`
  只收真正可导入的源文件，`limit` 1–20000 默认 2000；扫描中返回 `precondition_failed`，
  dry-run 返回计数/前 20 条/`limit_reached`；live 总是异步，`count==0` 不登记任务，
  `preview` 只给前 20 条，大任务状态也只回前 20 条路径（`truncated_preview=true`）；
- 异步任务状态 `queued/running/done/failed`，通过 `resource.import_status` 轮询；
  导入队列不发射 `task.progress/task.finished` 事件；
- 同时最多 8 个活动任务；显式路径单任务最多 256 条，`all=true` 单任务最多 20000 条；
  队列每帧最多推进 2 ms，每个任务每帧最多导入一个文件，`last_step_ms` 如实回报单片耗时；
- 成功时引擎写 `.import` 与导入产物；失败时恢复调用前的 `.import` 字节
  （无旧侧车则删除失败产物），源文件 sha256 不变；
- headless 下 `EditorFileSystem` 不自动扫描新文件：测试夹具必须预置，或显式刷新；
  运行期新文件由队列在 `find_file` 失败时调用 `update_file` 尝试纳入索引。

### 7.6 验收

- 创建材质 → 挂到 `material_override` → 保存 → 重开，引用仍有效（**G3b 已通过**）；
- 同一路径 `load` 两次得到同一实例（会话内，**G3b 已通过**）；
- 句柄释放后 `get` 返回 `stale_handle`，不崩溃（**G3b 已通过**）；
- 导入失败不改变原资源 sha256，且保留旧 `.import`（**G3b 已通过 S8**）；
- 100 次属性读写无泄漏（实例数回归，**G3b 已通过 100 次写不增长 handle**）。

---

## 8. 编辑器 UI 职能

### 8.1 负责

- 读编辑器状态：当前主屏幕、选中、面板、命令、日志；
- 切主屏幕、选中节点、执行命令、撤销/重做；
- 在 main thread 安全地操作编辑器；
- 给 AgentDock/Workbench 提供快照。

### 8.2 不负责

- 不模拟鼠标键盘作为默认手段；优先命令/状态层；
- 不直接构造/销毁编辑器单例；
- 不在游戏进程调用编辑器 API。

### 8.3 分层

| 层 | 手段 | 适用 |
|---|---|---|
| L1 命令层 | `EditorCommandPalette` / registered command | 有命令的动作，优先 |
| L2 状态层 | `EditorSelection`、`EditorInterface`、viewport state | 选择/相机/屏幕 |
| L3 输入注入 | `push_input` / viewport click | 只有前两层都没有时，危险档 |

规则：

- 每次写操作后重新读取真实状态，返回 `applied=true/false`；不把“代码执行过”当成功；
- `applied=false` 带 `warning` 说明期望/实际；
- UI 操作不进 `UndoRedo`（除非改场景数据）；不要污染用户撤销栈；
- 注入必须成对按下/释放，异常路径也要释放，不留悬挂按键；
- 坐标必须声明 `coordinate_space`；headless 视口尺寸小，不能假设真窗口坐标。

### 8.4 资源导入设置（G40）

- `resource.import_settings` 的 `get` 读源文件 `.import` 的 `importer` 与 `params`，`set` 改导入选项；
- 选项名与类型按导入器 `get_import_options()` 校验，未知选项返回 `invalid_params` + `available[]`；
- `reimport=true` 走 `EditorFileSystem::reimport_file_with_custom_parameters()`，`false` 只写 `.import`；
- `dry_run` 返回 `would_set` / `params_after`，不写文件；
- 只改导入设置，不做材质预览、贴图内容编辑或资源重新生成。

### 8.5 `editor.view`（G38）

- `state` 读主屏幕、2D/3D 工具、3D 吸附、相机与 2D zoom；
- `main_screen` 切主屏幕，`tool_mode` 切 2D/3D 工具，`snap` 改 3D 吸附；
- `camera` 写 3D 视口位置/旋转/距离/正交并 `update_camera(0)`，`focus` 聚焦选择；
- 2D zoom 只有读、没有公开 setter；3D lock/group/list_select 无独立快捷键或公开 setter；
- 相机与 UI 操作不写 `UndoRedo`，不改场景节点。

### 8.6 验收

- 切主屏幕/选中/命令后，独立快照读到一致状态；
- 连续 10 次 UI 操作后，用户撤销栈只包含真实场景编辑；
- 非法命令/屏幕名返回 `not_found` + `available[]`；
- headless 下不可用的截图/菜单返回 `unsupported`，不伪造成功。

---

## 9. 运行时与游戏命令桥

### 9.1 负责

- 启动/停止游戏进程，管理 `run_id` 生命周期；
- 日志尾部、退出码、截图；
- 输入动作注入、时间缩放/冻结、逐帧步进（G4）；
- 游戏命令桥：只调用游戏显式注册的命令；
- 当前进程退出：`engine.quit` 在编辑器和游戏进程都可用，T3、`runtime.control`、`dry_run`、确认门，`exit_code` 0..255；
- 项目设置与编辑器偏好：`engine.settings` 的 get/list/set，`value_type` string/int/float/bool/json，`save` 控制是否写盘；`scope=project`（默认）改 `ProjectSettings` 并写 `project.godot`，`scope=editor` 改 `EditorSettings`（仅编辑器进程，`save=false` 只改内存）；T3 + 确认门；
- 运行中场景：`runtime.scene` 管 SceneTree 状态/暂停/恢复/切场景/重载；`runtime.object` 的 `add/remove/reparent` 管实时节点结构，`remove/reparent` 走确认门；
- 运行中系统信息：`runtime.stats` 额外返回 `system/display/audio/rendering` 只读块，不开放原始服务器单例；
- 进程收尸与资源清理。

### 9.2 不负责

- 不启动任意可执行文件；只启动当前项目的 Godot 引擎；
- 不读写系统进程内存；不做反作弊绕过；
- 不把编辑器 API 带进游戏进程；
- 不反射调用任意 GDScript 方法。

### 9.3 进程模型

```text
RuntimeService
  runs: HashMap<run_id, Run>
Run {
  process: OS::ProcessID
  state: starting|ready|exited|timeout|stopped
  logs: ring buffer (200 lines)
  screenshot_dir: user://agent_runs/<run_id>/
  started_at, deadline
}
```

启动：

- 同一引擎二进制、非 `--editor` 模式、`--path <project>`；
- 参数数组直接传给 `OS::create_process`，不拼 shell；
- 环境变量白名单；不继承 agent 的 API key；
- 启动参数带一次性 `--agent-runtime-port` / `--agent-run-id` / `--agent-runtime-token`；
- 游戏进程里的同一模块启动最小 runtime 端点，只绑 `127.0.0.1`，只提供
  `ready / logs / capture / quit`，不接受通用工具调用；
- 启动后立即返回 `run_id`，不阻塞 main thread；
- 同一项目默认只允许一个运行实例；重复启动返回已有 `run_id` 或 `busy`。

停止：

- 先请求正常退出，宽限 2 s；再杀进程树；
- 必须 `wait` 收尸；记录 `exit_code`；
- 编辑器退出/会话关闭时统一清理；
- 失败也要清理，不把“已发出 kill”当“已退出”。

### 9.4 日志与截图

- 日志环形缓冲最多 200 行，超出 `truncated=true`；
- 截图写到 `user://agent_runs/<run_id>/capture.png`；
- headless 无渲染返回 `unsupported` + `reason="no_renderer"`；
- 截图不是“运行成功”的证据；必须同时有日志/状态/退出码；
- 截图路径不暴露项目外绝对路径给模型。

### 9.5 输入与时间（G4）

- `runtime.input` 只接受项目 `InputMap` 里已有的 action；未知 action 返回 `not_found` + `available[]`；
- 按下/释放必须成对；会话结束强制释放；
- `runtime.time` 只改 `Engine.time_scale` / `freeze`；冻结判据是 `elapsed` 不变、`frame_count` 仍涨；
- `runtime.step` 逐帧推进，带 `max_frames` 和超时；不允许无限步进；
- `runtime.scene` 管理 `SceneTree`：`state` 回读当前场景/paused/根子节点数，`pause`/`resume`
  设置 `SceneTree` 暂停，`change` 只接受存在的 `res://` `.tscn`/`.scn`，`reload` 重载当前场景；
  切场景/重载在帧末生效，调用方用 `state` 轮询 `scene_path`；不开放 `add_child`/`remove_child`/
  `reparent`，结构增删要走单独的白名单工具；
- 输入注入不是“伪造 InputEvent”；游戏脚本必须在 `_process` 轮询 action（v1 已知限制）。

### 9.6 游戏命令桥

游戏作者在项目里注册：

```gdscript
# 名称、参数 schema、处理函数；只有注册过的命令可见
AgentCommands.register("spawn_enemy", {
    "args": {"type": "String", "count": "int"},
    "handler": func(args): ...
})
```

规则：

- 命令表由游戏进程持有；agent 只通过 `runtime.command` 调用；
- 未注册命令不可见；不存在“按名字反射任意方法”；
- 参数按 schema 校验；处理函数返回值必须可序列化；
- 命令执行在主线程；长任务返回 `task_id`，不阻塞帧；
- 命令不能绕过游戏自身权限/反作弊；agent 不是游戏管理员。

### 9.7 验收

- 启动 3 次，无孤儿进程；`stop` 后端口/文件锁释放；
- 超时后进程树被杀，`exit_code` 可读；
- headless 截图明确 `unsupported`，真窗口截图非空且尺寸正确；
- 未注册命令 `not_found`，注册命令成功；
- 冻结时 `elapsed` 不变、`frame_count` 增长。
- `engine.quit` 未确认返回 `confirmation_required`、dry-run 不退出、越界退出码 `invalid_params`、确认后进程以指定码退出 16 项（G34 已通过，见 `docs/38`）。

---

## 10. LLM 与 Agent 循环

### 10.1 负责

- Provider 适配（OpenAI 兼容/Anthropic/本地）；
- 流式输出、工具调用解析、重试；
- 上下文构建、裁剪、摘要；
- 视觉输入（截图 → image block）；
- 把模型决策接到 ToolRegistry，不绕过能力位。

### 10.2 不负责

- 不把 API key 写入日志/仓库/工具结果；
- 不在工具实现里发 LLM 请求；
- 不让模型直接执行 shell/任意代码；
- 不把模型自述当验收证据。

### 10.3 上下文模型

```text
Context {
  system_rules
  project_summary      // 文件/场景/资源索引摘要
  task_state
  recent_messages      // 最近 N 轮
  tool_traces          // 最近 M 条，失败单独保留
  evidence             // 日志/截图/诊断引用
}
```

- 工具结果只回必要字段，长文本分页；
- 截图以引用/图像块传递，不把 base64 存历史；
- 同一错误第二次出现必须换策略，不重复同一调用；
- 上下文超限先裁旧对话，再裁工具结果，不裁系统规则和当前任务。

### 10.4 工具调用

- 模型输出的工具名映射到 registry；未知工具返回 `not_found` 并附可用前缀；
- 参数按 schema 校验；不合法返回 `invalid_params`，不让模型猜；
- 每次调用记录 `call_id`、耗时、错误码、undo_seq；
- 工具结果回模型前脱敏：绝对路径、token、环境变量不出现；
- 模型要求危险操作时，必须经过确认门；模型不能自己确认。

### 10.5 失败修复

```text
执行 → 失败
  → 归类（参数/前置/冲突/超时/外部）
  → 第一次：按 fix 字段修正
  → 第二次同因：换工具/换路径/缩小范围
  → 仍失败：停止，报告证据，不胡改
```

- 不允许“多试几次总会过”；
- 不允许删除失败测试/放宽验收来“通过”；
- 不允许覆盖用户未确认的改动；
- 外部阻塞（账号/网络/设备）标 `blocked-external`，不标 `failed`。

### 10.6 验收

- 10 个真实任务 ≥9 成功（G5）；
- 每个任务至少一个独立证据（诊断/运行/截图/读回）；
- 模型看不到未授权工具；
- 取消后不再发请求；
- 密钥不出现在日志/工具结果/提交。

---

## 11. Workbench 与 AgentDock

### 11.1 负责

- 原生 Dock：状态、输入、最近调用、错误；
- Workbench：聊天、任务步骤、工具轨迹、Diff、Problems、文件跳转；
- 以快照刷新，不阻塞主线程；
- 让用户能接受/拒绝 patch、确认危险操作、回滚检查点。

### 11.2 不负责

- 不实现业务逻辑；
- 不直接调工具；
- 不持有 Session 内部对象；
- 不在 UI 线程做文件 IO/网络。

### 11.3 刷新模型

- `AgentHost::snapshot()` 返回不可变 `Dictionary`（或专用结构）；
- UI 以 2–10 Hz 合并刷新；序列号不变跳过重建；
- 日志/轨迹只追加，不整块重绘；
- 大 Diff 分页/折叠，不在 UI 线程解析全文件；
- 任何 UI 操作转成 `AgentHost` 命令，不直接改服务。

### 11.4 验收

- 流式输出时主线程 ≤1 ms/帧；
- 空闲帧额外开销 p50 ≤20 µs / max ≤100 µs；
- 10k 行轨迹不卡顿（分页/虚拟化）；
- 关闭面板不停止 agent/不丢任务；
- 确认/拒绝按钮的结果能在下一次快照读到。

---

## 12. 协议与外部控制面

### 12.1 负责

- 内部 ABI 与外部 JSON-RPC/MCP 的适配；
- 版本协商、能力位、错误码映射；
- 外部客户端连接/断开/事件；
- 可选 Rust 控制面（多模型/编排）。

### 12.2 不负责

- 不在引擎内实现 MCP 业务逻辑；
- 不让外部客户端绕过能力位；
- 不重复实现工具循环；
- 不把内部 `Variant` 直接暴露成不稳定 JSON。

### 12.3 边界

| 层 | 协议 | 用途 |
|---|---|---|
| 引擎内 | `ToolCall` / `ToolResult`（`Variant`） | 零 JSON 热路径 |
| 外部适配 | JSON-RPC 2.0 over WebSocket | 兼容 v1/外部客户端 |
| 可选 MCP | Rust 侧车 | 多模型/外部 agent |

规则：

- 外部请求先映射为内部 `ToolCall`，再过同一 registry/能力位/确认门；
- 错误码映射表固定；未知内部错误 → `internal`，不泄露堆栈；
- 事件订阅是逐条、保序、至少一次的单向通知：`agent/event` 覆盖工具完成与场景版本变化，`agent/log` 覆盖进程内日志增量；事件环 1024 条、订阅响应最多 256 条 backlog，每帧最多 100 event / 200 log，客户端按 `seq` 去重；
- 协议版本不兼容直接拒绝；不做静默降级；
- Rust 侧车失败不影响编辑器；不把 Rust 作为热路径依赖。

### 12.4 验收

- 外部客户端只能看到授权工具；
- 断线/重连不产生重复写；
- 协议 golden test 覆盖握手、错误、取消、事件；G43 真机覆盖订阅、退订、backlog、日志推送与非法过滤；
- 引擎无 Rust 进程时仍可本地工作。

---

## 13. 横切关注点

### 13.1 安全与隐私

- 默认只读；写操作显式授权；
- 路径沙箱；不读项目外凭据；
- 不执行任意 shell；不反射任意方法；不写进程内存；
- 日志/工具结果脱敏：token、Authorization、环境变量、用户主目录；
- 确认门只由权威一处签发；工具不能自授权；
- 危险操作可回滚；不可回滚必须确认 + 记录。

### 13.2 可观测性

必须记录：

- 工具名、call_id、耗时、错误码、undo_seq；
- 任务步骤状态、证据引用；
- Runtime `run_id`、进程 ID、退出码、日志尾部；
- Patch 事务 ID、文件数、冲突；
- 模型请求耗时、token 使用（不含密钥/完整 prompt）。

禁止：

- 把完整文件内容/截图像素写日志；
- 把 API key 写任何持久化位置；
- 用日志当唯一验收证据。

### 13.3 错误分类

| 类别 | 例子 | 处理 |
|---|---|---|
| 参数 | 类型/范围/未知键 | 模型修正后重试 |
| 权限 | 工具不可见/路径拒绝 | 提升授权或换路径，不重试同调用 |
| 冲突 | 文件/场景版本变化 | 重读后重生成 |
| 前置 | 没打开场景/没项目 | 按 `fix` 补前置 |
| 超时 | 运行/脚本超预算 | 收尸，缩小任务 |
| 外部 | 网络/账号/设备 | `blocked-external`，不反复重试 |
| 内部 | 断言/未捕获异常 | 停止，报告证据 |

### 13.4 性能口径

性能结论必须写：指标、样本数、预热、环境、数据规模、取值方式（p50/p99/max）、代码版本。
未定口径只报观察值，不写“达标”。G0 预算见 01 §5；长期预算见 00 §8。

---

## 14. 职能分工与阶段映射

| 职能域 | 主要交付 | 依赖 | 阶段 |
|---|---|---|---|
| 产品/任务 | 任务状态机、验收证据 | core | G1/G5 |
| Core | AgentHost、Session、能力位、错误码 | 引擎 | G0/G1 |
| Tooling | Registry、ABI、确认门、审计 | core | G1 |
| Workspace | read/search/patch/diagnostics/Git | core | G0/G2 |
| Scene | query/mutate/open/save、Undo | core/tooling | G0/G3 |
| Resource | query/mutate/import、生命周期 | core/tooling | G3 |
| Editor UI | 状态/选中/命令/撤销 | core | G2/G6 |
| Runtime | 进程/日志/截图/输入/时间/命令桥 | core | G0/G4 |
| LLM | Provider/流式/上下文/视觉 | tooling | G5 |
| Workbench | 聊天/轨迹/Diff/Problems | core/UI | G6 |
| Protocol | JSON-RPC/MCP 适配 | core/tooling | G7 |
| Quality | 测试/性能/发布 | 全部 | 每阶段 |

阶段出口：

- G0：01 §4 的 10 项全过；
- G1：能力位/确认/错误码/取消单测 + 假服务端；
- G2：patch 冲突/回滚/诊断/Git 检查点；
- G3：场景/资源批量与 Undo 回归；
- G4：游戏模式/进程收尸/命令桥；
- G5：10 个真实任务 ≥9；
- G6：UI 不阻塞 + Diff 接受/拒绝；
- G7：外部客户端/打包/基准。

## 15. G64 十四项能力补充

| # | 能力 | 契约 |
|---|---|---|
| 1 | AnimationTree `Object` 参数 | `animation.tree action=set` 的 `parameters` 值为 `null`、`{"resource":"res://..."}`、`{"node":"/root/..."}`、`res://` 或 `node://` 字符串；资源必须存在、节点必须在编辑场景内；按 `PropertyInfo.hint_string` 做 `is_class()` 校验；`parameters/playback` 是只读运行时句柄，不出现在参数列表 |
| 2 | 播放中编辑 | `active=true` 时允许写 `parameters`，写入后保持 active；回包同时给 `changed` 与实际值 |
| 3 | 状态机类型/分组 | `animation.tree_graph action=machine.set` 必填 `state_machine_type=root/nested/grouped/group`；`machine_path` 解析嵌套状态机；回 `machine_path/state_machine_type/machine_changed`；`animation.tree_query` 顶层回 `state_machine_type` |
| 4 | 音频实时 DSP | `audio.mutate effect.add` 可创建 `AudioEffectAgentDSP`；参数 `gain_db` -60..24、`drive` 0..1、`tone` 0..1、`low_cut_hz` 0..2000、`mix` 0..1；效果器进总线链后由 `audio.query` 回读 |
| 5 | 逐 send 增益 | `audio.mutate bus.set send_gain_db` 在源总线效果链末尾插入或更新 `AudioEffectAgentSendGain`；范围 -80..24 dB；`audio.query` 回 `send_gain_db/has_send_gain` |
| 6 | 材质离屏预览 | `material.query preview=true` 优先取 `EditorResourcePreview` 缓存；未命中 `queue_resource_preview` 并回 `preview_pending=true`；成功回 `preview:{width,height,format,bytes,base64}` + 顶层 `preview_encoding=base64`、`preview_mime=image/png`；只接受已保存 `res://` 材质 |
| 7 | 3D 拖拽手势 | `editor.view action=drag` 增加 `space=2d|3d` 与 `viewport_index` 0..3；返回 `selected_before/selected`；只承诺指针 press/motion/release 送达，不承诺 gizmo 命中后的变换 |
| 8 | 跨场景批量 | `scene.mutate scenes[]`：`kind=tilemap|gridmap|node`、`scenes` 1..32、`node`、`operations` 1..512、`save=true`；逐场景 `ResourceLoader::load`→`PackedScene::instantiate`→改 `TileMapLayer`/`GridMap` 或执行 node 的 `set/add/remove/rename/move`→`pack`→`ResourceSaver::save`；`atomic=false` 时逐场景保存，`atomic=true` 先全部准备再统一提交、保存失败按原始字节回滚；无跨场景 Undo |
| 9 | 多进程日志聚合 | `logs.file` 增加 `paths`（≤32）、`scan`、`directory`（默认 `user://logs`）；按 mtime 排序合并尾部后取最后 `lines`；回 `files/entries(file/line/mtime)/lines/matched/returned/truncated` |
| 10 | 事件持久化 | `AgentHost` 追加 `user://agent_events.jsonl`（JSONL、逐条 flush、>8 MB 轮转 `.1`）；重启从文件恢复 `next_event_seq`；`agent/subscribe since_seq` 早于内存环时从文件回放；`"task"` 过滤匹配 `task.*` |
| 11 | 长任务进度 | `ResourceImportQueue::submit` 发 `task.queued`，`tick` 每文件发 `task.progress`（`task_id/total/completed/percent/status/last_path/last_ok/step_ms/elapsed_ms`），`_finish` 发 `task.finished`（`ok/error/elapsed_ms`） |
| 12 | 归档压缩/加密/锁 | `task.cleanup archive_compression`（ZSTD、magic `TASK`、8 KB block）与 `archive_password`（AES256、8..256）互斥；`restore_password` 解加密归档；按 `GDEC`/`TASK` 文件头自动识别；`_save()` 用 `user://agent_tasks.json.lock` 目录互斥（100×10 ms，>10 s 视为陈旧锁） |
| 13 | 进程启动设置 | `engine.relaunch`（`runtime.control` / T3 / dry-run / 确认门）：`args` ≤64、`project_path`、`quit_current`、`open_console`；`OS::create_process(OS::get_executable_path(), args, &pid, open_console)`；`quit_current` 时 `SceneTree::quit(0)`；启动参数不可原地修改，只能起新进程 |
| 14 | 渲染设置 | `engine.render`（`editor.control` / T2 / dry-run）：`action=get/set`、`viewport=root|editor_3d`、`msaa_2d/msaa_3d/screen_space_aa`、`use_taa`、`use_debanding`、`scaling_3d_mode`、`scaling_3d_scale`、`mesh_lod_threshold`；`-1` 表示不改；只改实时 Viewport，不持久化 |

## 15.1 G65 统一引擎对象层

`engine.object` 在 G23 的 create/get/set/call/release/list 上增加 `attach` / `inspect`，并让原有操作对借入对象生效：

| action | 契约 |
|---|---|
| `attach` | `kind=auto/node/resource/singleton`；node 只接受编辑场景根内逻辑路径 `/root/<root>/...`；resource 只接受存在且位于 `res://` 的路径，`CACHE_MODE_REUSE` 加载；singleton 只接受 `Engine::is_singleton_editor_only()` 为真的单例；`dry_run` 只回 `would_attach`，不建句柄 |
| `inspect` | 回 `class/inherits/instance_id/attached/origin/label/script`、`properties[]`、`methods[]`、`signals[]`、`counts/truncated/missing`；`names` 最多 256，`limit` 1..256 |
| `get`/`set`/`call` | 对 attached 对象沿用属性/方法校验；`handle_objects` 默认 true，把返回 Object、数组/字典中的 Object 递归转句柄，单次最多 64 个；attached 的写/非只读调用走动态确认门，确认后回 `raw=true`、`undo_recorded=false` |
| `release` | 借入对象只释放租约，回 `object_preserved=true`；不删除场景节点/资源/单例 |
| `list` | 每条回 `attached/origin/label`，区分游离对象与借入对象 |

`attach` 的对象所有权：`create` 的游离对象由 store 销毁；`attach` 的 Node/单例用 `ObjectID` 做 stale 校验，`RefCounted`/`Resource` 用强 `Ref` 保活；同一会话对同一对象重复 attach 复用句柄。`engine.object` 仍是 `editor.control` / T3 / editor-only / `dry_run`，拒绝 `free/queue_free/add_child/reparent` 等生命周期方法。编辑器内自定义脚本方法要求脚本为 `@tool`（否则没有 `script_instance`），失败回包带 `script_instance=false` 与原因。真机 69 项，见 `docs/69`。

## 15.2 G66 运行时操控层

G66 把统一对象层和输入能力从编辑器扩展到游戏进程，目标是让 agent 在运行中的游戏里能像人一样“看对象、点按钮、按键、读回结果”：

| 工具 | 契约 |
|---|---|
| `runtime.object` | `run_id` + `action=tree/attach/inspect/get/set/call/add/remove/reparent/release/list`；`tree` 从 `/root` 或指定节点 BFS，`depth` 0..16、`limit` 1..2000；`attach` 的 `kind=auto/node/resource`，node 解析 `/root` 下路径，resource 只收存在 `res://` 且 `CACHE_MODE_REUSE`；`inspect` 回类/继承/`instance_id`/节点或资源标志/脚本/属性/方法/信号；`get/set/call` 复用编辑器对象层的类型收敛与句柄化，`call` 校验方法存在、arity、参数类型并拒绝生命周期方法；`add` 只接受可实例化 `Node` 子类（拒绝 `SceneTree/MainLoop/Window/Viewport/SubViewport`），`parent` 必须在树内，`dry_run` 只校验；`remove` 默认 `queue_free`，`reparent` 拒绝自身/后代和当前场景根；`release` 只释放租约，`object_preserved=true` |
| `runtime.command` | `action=list/describe/call`；`list` 只列 `AgentHost.register_command` 注册项；`describe` 回命令的 `{name,schema}`；`call` 保持原有游戏命令调用 |
| `runtime.input` | `kind=action/key/mouse_button/mouse_motion/mouse_wheel`；`key` 用 `find_keycode` 构造 `InputEventKey`；鼠标按钮支持 `left/right/middle/wheel_up/wheel_down`；`position` 按根视口尺寸归一化，`mouse_motion` 支持 `relative`，`mouse_wheel` 支持 `factor`；`runtime.release_all` 同时释放按下的 action 与鼠标按钮 |

边界与安全：`runtime.object` 是 T3、editor-only、`runtime.control`、requires `runtime.read`，未确认的 raw 写/非只读调用回 `confirmation_required`，确认后仍回 `raw=true`、`undo_recorded=false`，不进 `UndoRedo`、不改 `scene_version`；`add/remove/reparent` 是显式生命周期动作，`remove/reparent` 走确认门，`add` 只创建无脚本节点。`runtime.input` 只发 Godot `InputEvent`，不承诺 OS 级全局输入、窗口外点击或游戏一定消费；必须回读游戏状态（如 `get_state`）验证。`runtime.object` 的自动句柄单次≤64、store≤256；脚本方法未实例化时回 `script_instance=false`。真机直接端点 71 项、真实工具层 36 项，见 `docs/91`。

## 15.3 G67 游戏内 Control/UI 与拖拽

G67 在游戏进程里补两条“像人一样操作”的路径：

| 工具 | 契约 |
|---|---|
| `runtime.ui` | `action=query`：从 `/root` 或指定 `path` 子树 BFS Control，`name/text` 大小写不敏感子串、`type` 走 `is_class`、`visible_only` 默认 true、`depth` 0..16、`limit` 1..500，回 `path/name/class/text/visible/visible_in_tree/disabled/mouse_filter/focus_mode/rect/center` 与 `truncated`、视口/窗口尺寸。`action=click`：按精确 `path` 找 Control，校验可见、非 `MOUSE_FILTER_IGNORE`、非 disabled、非空矩形、根视口内，向中心注入 motion→press→release；hidden/disabled/ignore/subview/outside-viewport 分别回 `not_clickable`/`unsupported` 与 `reason`；`dry_run=true` 只回 `would_click` 与坐标。`action=focus`：校验可见且 `focus_mode != FOCUS_NONE`，`grab_focus()` 后回 `has_focus_before/after/focused`；不可见回 `hidden`、不可聚焦回 `focus_mode_none`、拒绝聚焦回 `focus_rejected`。`action=type`：目标必须是 `LineEdit/TextEdit`，`clear=true` 先清空，`text` 插入光标处，`LineEdit` 可 `submit=true` 经 `text_submitted` 提交；回 `text_before/text_after/caret/focused/typed/submitted/changed`；非文本控件回 `invalid_params`，不可编辑回 `not_editable`。`action=scroll`：目标是 `ScrollContainer` 或其后代，`child` 走 `ensure_control_visible()`，`delta_x/y` 相对滚动、`absolute_x/y` 绝对定位；回 `container/scroll_before/scroll_after/scroll_max/scrolled`；`absolute_x/y` 的 `-1` 是“未提供”哨兵，只有 `>= 0` 才覆盖位置；只传 `path` 是只读查询，不改滚动 |
| `runtime.input kind=drag` | 一次调用完成到 `from` 的 approach motion→press→`steps` 次 `from→to` 线性 motion→release；`from/to` 为根视口归一化坐标，`button` 支持 left/right/middle，`steps` 1..64；拖拽期间临时关闭累积输入，保证每条 motion 独立送达；目标键已按下时回 `precondition_failed` |

`runtime.ui` 是 T3、editor-only、`runtime.control`、requires `runtime.read`、`dry_run=true`；五个 action 共用同一分级。`kind=drag` 沿用 `runtime.input` 的 T3 / `runtime.control` 分级。

边界：只处理 `Control`；不做遮挡检测，点击成功只代表事件已注入，业务是否执行要回读游戏状态；不直接改控件属性（仍走 `runtime.object set/call`）；不覆盖 3D 物理拾取、OS 级输入或窗口外点击。`type` 只走控件文本 API 与 `text_submitted`，不注入 IME/组合键；`TextEdit` 的提交语义未定，`submit=true` 直接拒绝。`scroll` 不做遮挡检测，也不覆盖 `ItemList/Tree/TabBar` 自带选择语义。headless 根视口可能只有 2×2，点击会跳过 `outside_viewport` 校验，并在 headless 下补 `notify_mouse_entered` 与目标控件的 `NOTIFICATION_MOUSE_ENTER`，否则 `BaseButton` 因 `status.hovering=false` 不触发 `pressed`。真机直接端点 63 项、真实工具层 21 项，见 `docs/255`；G67 原始 43 项见 `docs/71`。

## 15.4 G68 截图、3D 拾取、扩展输入与等待

G68 补“看见结果、点中 3D、等到状态变化”：

| 工具/参数 | 契约 |
|---|---|
| `runtime.capture` | T3、editor-only、`runtime.control`、requires `runtime.read`；每次调用都从根视口取新图，默认写 `user://agent_runs/<run_id>/capture-<ticks>.png`；`save_to` 只接受 `user://agent/` 下的 `.png`；`max_width` 0..4096 等比缩小；headless 回 `unsupported/reason=no_renderer` |
| `runtime.pick` | T3、editor-only、`runtime.control`、requires `runtime.read`；`position` 根视口归一化坐标，`Camera3D::project_ray_origin/normal` 生成射线，`PhysicsRayQueryParameters3D` + `PhysicsDirectSpaceState3D::intersect_ray`；支持 `collision_mask`、`collide_with_bodies/areas`、`exclude` 路径、`max_distance`；回 `hit/collider_path/collider_class/collider_id/point/normal/distance/shape/face_index` |
| `runtime.input kind=keys` | `keys` 字符串数组按顺序按下/释放，组合键先按修饰键再按主键 |
| `runtime.input kind=joypad_button` | `joy_button` 名称或索引，注入 `InputEventJoypadButton` |
| `runtime.input kind=joypad_motion` | `joy_axis` 名称或索引 + `axis_value` -1..1，注入 `InputEventJoypadMotion` |
| `runtime.input hold_ms` | 0..10000；按下后由游戏 `poll()` 的到期队列释放，不阻塞游戏主线程 |
| `runtime.input kind=drag path` | `path` 至少两个归一化点；approach→press→逐点 motion→release；空路径回退 `from/to/steps` |
| `runtime.wait` | T3、editor-only、`runtime.control`、requires `runtime.read`；`mode=frames/milliseconds/command/property/signal`，`timeout_ms` 100..60000、`poll_ms` 1..1000；`command` 按 `expected` 子集匹配返回 `value`，`property` 用 `{"value": ...}` 包标量，`signal` 需 `path` + `signal` 并返回触发参数；超时回 `timeout + timed_out=true + last` |

边界：截图只覆盖根视口，不覆盖 `SubViewport`/离屏；`pick` 只覆盖 3D 物理，不覆盖 2D 自绘、屏幕像素颜色或遮挡可见性；输入只发 Godot 事件，业务成功必须回读命令/属性；`runtime.wait` 是编辑器主线程轮询；G94 起 `mode=signal` 在游戏进程内部 `watch/poll/unwatch` 一次节点信号并返回参数，其余模式仍按帧/墙钟/命令/属性轮询，长动画优先用 `signal`、`frames` 或游戏命令条件。真机直接端点 headless 36 项、真窗口 43 项、真实工具层 30 项，见 `docs/72`。

## 15.5 G69 指定 Viewport / SubViewport 的截图与拾取

G69 给 `runtime.capture` 和 `runtime.pick` 增加可选 `viewport` 路径：

| 参数/行为 | 契约 |
|---|---|
| `viewport` | string，默认 `""`；空串表示根视口；非空时必须是场景树里的 `Viewport`（含 `SubViewport`/`Window`），否则 `not_found` |
| `runtime.capture viewport` | 抓该视口的 `get_texture()->get_image()`；`SubViewport` 需 `render_target_update_mode=UPDATE_ALWAYS`；`max_width`/`save_to`/唯一文件名与根视口共用；返回实际 `width/height` 与 `viewport` 路径 |
| `runtime.pick viewport` | 用该视口的 `Camera3D` 和 `find_world_3d()`；`position` 按该视口尺寸归一化；返回 `viewport/camera_path/viewport_width/viewport_height` 与命中信息 |
| 默认行为 | 不传 `viewport` 时完全保持 G68 的根视口语义 |

边界：只支持场景树内已存在的 `Viewport`，不抓离屏纹理/外部窗口；`SubViewport` 不持续渲染时可能拿到旧帧；pick 仍只回答第一个 3D 物理命中；`runtime.input` 的鼠标坐标仍只按根视口，未做 SubViewport 局部坐标变换。真机直接端点 headless 7 项、真窗口 9 项、真实工具层 7 项，见 `docs/73`。

## 15.6 G70 向指定 Viewport / SubViewport 注入鼠标与 UI 点击

| 行为 | 契约 |
|---|---|
| `runtime.input viewport` | string，默认 `""` 表示根视口；G70 时只对 `mouse_button/mouse_wheel/mouse_motion/drag` 生效，G71 起 key/keys/joypad 也接受，`action` 仍全局 |
| 坐标 | `position`/`relative`/`from`/`to`/`path` 按目标视口 `get_visible_rect().size` 归一化 |
| 注入 | 根视口 `Input::parse_input_event`；非根视口 `Viewport::push_input(event, true)`，使用该视口本地坐标 |
| 状态 | 每个视口独立 `last_position`、鼠标按键位与 headless hover 标记；退出时逐视口补 release |
| `runtime.ui.click` | 按 `control->get_viewport()` 选择目标视口，SubViewport 内 Control 也可点击；返回 `data.viewport` |
| 返回 | 鼠标类回包带 `viewport`、`viewport_width`、`viewport_height` |

边界：G70 时只支持场景树内真实 `Viewport`，且键盘/手柄仍走全局 `Input`；G71 起 `runtime.input/capture/pick` 也接受 `SubViewportContainer`，key/keys/joypad 可走目标视口，`action` 仍全局。不发送 OS 级事件；`runtime.ui` 仍只处理 Control。真机直接 headless 15 项、真窗口 15 项、工具层 headless/headful 各 10 项，见 `docs/74`。

## 15.7 G71 SubViewportContainer 坐标映射与多视口键盘/手柄

| 行为 | 契约 |
|---|---|
| `runtime.input viewport` 目标 | `Viewport`/`SubViewport` 按视口尺寸归一化；`SubViewportContainer` 按容器 `get_size()` 归一化后映射到唯一子视口 |
| 容器映射 | `stretch=true` 用 `position / max(1, stretch_shrink)`；`stretch=false` 恒等映射，超出子视口尺寸回 `invalid_params` |
| 键盘/手柄 | `key`/`keys`/`joypad_button`/`joypad_motion` 带 `viewport` 时走 `Viewport::push_input(event, true)`；不再回 `invalid_params` |
| `action` | 仍走全局 `Input::action_press/action_release`，带 `viewport` 回 `invalid_params` |
| 定时释放 | `hold_ms` 的 `TimedRelease` 记录目标视口 `ObjectID`，到点向同一视口补 release |
| 请求关联 | 编辑器到游戏端点的每个请求带递增 `id`，端点原样回传；迟到/超时的旧回包按 `id` 丢弃，不能串到下一次调用 |
| `runtime.capture/pick viewport` | 也接受 `SubViewportContainer`，解析到其唯一子视口；返回 `data.container` 与 `data.viewport` |
| 返回 | 输入回包带 `viewport`、可选 `container`、`input_space`、`viewport_width/height`、`coordinate_width/height` |

边界：容器必须恰好有一个 `SubViewport` 子节点；多个子视口直接传目标视口路径。`push_input` 的 key/joypad 不会更新全局 `Input` 的 action 状态，`Input.is_action_pressed()` 不会因此为 true；要测全局 action 仍用 `kind=action` 且不带 `viewport`。不发送 OS 级事件；不检查可见/遮挡。真机直接 headless 32 项、真窗口 33 项、工具层 headless/headful 各 13 项，见 `docs/75`。

## 16. 未决问题（实现前必须定）

1. ~~`workspace.search` 的索引是会话级还是进程级？缓存失效策略？~~ → G2 定为**不建索引**：每次调用按 `include/exclude` 扫描文件，返回 `scanned_files/scanned_dirs`；没有跨调用缓存，因此不存在会话级/进程级失效问题。
2. ~~`scene.mutate` 的批量上限和单事务最大节点数？~~ → G3a 定为 **单批最多 256 个操作**，超过
   `too_large`；单事务节点数由操作数间接约束，后续如需硬上限再单独加。
3. ~~资源句柄租约的过期策略（会话结束/显式释放/GC）？~~ → G3b 定为**会话级租约**：句柄绑定 `session_id`，`resource.release` 或会话关闭时移除租约；句柄不复用，资源由 `Ref` 保活到最后一个租约释放。
4. Runtime 是否允许同时运行多个项目实例？G0 先禁止。
5. ~~游戏命令桥的注册 API 放 GDScript autoload 还是 C++ 单例？~~ → G4 定为 `AgentHost` C++ 注册表，GDScript 通过 `register_command/unregister_command/list_commands` 绑定。
6. ~~外部协议是否保留 v1 JSON-RPC 兼容？~~ → G7 定为本地 NDJSON JSON-RPC，不保留 v1 传输；不是 MCP transport。
7. ~~Rust 侧车的边界：只做 MCP，还是也做多模型路由？~~ → v2 不引入 Rust 控制面；外部入口是引擎内小适配器。要接标准 MCP 客户端时再放控制面，不改引擎工具路径。
8. 截图/日志的保留周期与磁盘上限？当前**没有自动清理**：`runtime.capture` 默认把 PNG 落在 `user://agent_runs/<run_id>/`，`save_to` 可在 `user://agent/` 下改路径；调用方需自行清理，保留策略仍未定。

这些问题的答案必须写回本文或 ADR，不允许在代码里“先用一个默认值”长期漂移。