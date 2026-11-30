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
  → done           所有验收有证据
  → failed         不可恢复，保留证据
  → cancelled      用户/超时取消
```

约束：

- 进入 `done` 前必须至少有一条独立证据（不是工具自述）；
- `repairing` 不允许无限循环；同一错误码连续两次无新证据 → `failed`；
- 每个写步骤必须绑定 `step_id`，工具结果回填该步骤；
- 取消是协作式的：`cancel_requested` 在每个工具边界检查；已开始的不可中断操作如实完成并记录。

### 2.4 任务数据

```text
Task {
  id, title, state, created_at, updated_at
  steps[]: {
    id, intent, tool, args_digest, state,
    result_digest, evidence[], error_code, started_at, ended_at
  }
  acceptance[]: { description, evidence, passed }
  checkpoint_ids[]
}
```

`args_digest` / `result_digest` 只存摘要，不存完整参数和文件内容；证据存路径、sha256、
截图引用、日志行号。

### 2.5 验收

- 任务状态可从 UI 和 `task.status` 读取，刷新不丢；
- 任一 `done` 任务的每个验收项都有证据引用；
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

- 上限 4 MiB；超过 `too_large`；
- UTF-8/UTF-8 BOM；其他编码 `decode_failed`；
- 返回 `bytes`（磁盘）、`text`（解码后）、`truncated`、`next_offset`；
- 不静默替换非法字符；不把二进制当文本。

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
    {op:"create", parent? | parent_handle?, type | scene_path, name, properties?, groups?},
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
携带后重试才提交。`resource.import` 单任务达到 8 条路径时同样走动态确认门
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
- 组名 strip 后必须非空，同一数组不得重复，同一操作不能既加又删；
  加已存在组/删不存在组是幂等 no-op 并给 warning；组与同批 delete 冲突整批拒绝；
- 批量 delete 达到 2 个 delete 操作或 10 个节点时，非 dry-run 且未确认返回
  `confirmation_required`，host 按 session+tool+args 摘要签发一次性 `confirm_token`；
- 同一批内不允许对同一节点或其祖先/后代同时操作，也不允许 create 后立即引用新节点；
- `undo_seq` 当前是模块内单调计数器，不是 `EditorUndoRedoManager` 的 history/action id。

### 6.6 打开/保存

> `scene.open` / `scene.save` 已是产品工具（G3a，18 工具契约的一部分）；规则如下。

- `scene.open` 只打开 `.tscn`/`.scn`；不打开任意文本；`reload=true` 遇到未保存修改返回 `conflict`；
- 保存前检查未保存修改/只读文件/路径沙箱；目标已存在且非当前路径时必须 `overwrite=true`；
- 保存失败恢复目标原字节；新目标失败时删除半成品，不写半截；
- 保存后刷新 `EditorFileSystem` 并失效读取缓存，但不依赖 headless 自动扫描。

### 6.7 验收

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
  `resource.save`；目标已存在时还必须显式 `overwrite=true`。

### 7.5 导入

G3b 已实现 `ResourceImportQueue` 与两个工具：

- `resource.import` 只接受 `res://` 内的源文件；默认 `async=true` 返回 `task_id`，
  `async=false` 才同步阻塞；`dry_run` 只返回 `would_import`，不建任务；
- 异步任务状态 `queued/running/done/failed`，通过 `resource.import_status` 轮询；
  导入队列不发射 `task.progress/task.finished` 事件；
- 同时最多 8 个活动任务，单个任务最多 256 条路径；队列每帧最多推进 2 ms，
  每个任务每帧最多导入一个文件，`last_step_ms` 如实回报单片耗时；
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

### 8.4 验收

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
- 事件是合并心跳，不是变更流；不保证逐条；
- 协议版本不兼容直接拒绝；不做静默降级；
- Rust 侧车失败不影响编辑器；不把 Rust 作为热路径依赖。

### 12.4 验收

- 外部客户端只能看到授权工具；
- 断线/重连不产生重复写；
- 协议 golden test 覆盖握手、错误、取消、事件；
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

## 15. 未决问题（实现前必须定）

1. `workspace.search` 的索引是会话级还是进程级？缓存失效策略？
2. ~~`scene.mutate` 的批量上限和单事务最大节点数？~~ → G3a 定为 **单批最多 256 个操作**，超过
   `too_large`；单事务节点数由操作数间接约束，后续如需硬上限再单独加。
3. 资源句柄租约的过期策略（会话结束/显式释放/GC）？
4. Runtime 是否允许同时运行多个项目实例？G0 先禁止。
5. 游戏命令桥的注册 API 放 GDScript autoload 还是 C++ 单例？G4 前定。
6. 外部协议是否保留 v1 JSON-RPC 兼容？G7 前定。
7. Rust 侧车的边界：只做 MCP，还是也做多模型路由？G7 前定。
8. 截图/日志的保留周期与磁盘上限？

这些问题的答案必须写回本文或 ADR，不允许在代码里“先用一个默认值”长期漂移。
