# 21 · 原生 Agent 工作台重构

> 状态：**方案，未实施**。本文只定目标、边界、分层与验收，不改现有行为。
> 现有 114 个工具、JSON-RPC 协议和 P14 真机结果都是基线，不能为了“重构”把它们弄丢。

## 1. 一句话目标

把 agent 从“端口后面的工具服务器”变成 **Godot 编辑器里的原生开发工作台**：

- 在编辑器内完成对话、看工具轨迹、看 Diff、接受/拒绝代码修改；
- 能读/改项目代码（GDScript 原生；C#/shader 作为后续适配）；
- 能改场景/资源，所有场景改动继续走 `UndoRedo`；
- 引擎内路径用 C++ 直接调用，不经过 JSON 编组；
- 外部 MCP/多模型编排继续留在 Rust 侧车，不把两套职责揉成一个进程。

## 2. 不做什么

| 不做 | 原因 |
|---|---|
| 运行中的编辑器热替换自己的 C++ 二进制 | Windows 会锁住正在运行的 `.exe`；改 `agenthost` 必须外部编译并重启 |
| 把 Rust 控制面整体并进 C++ | MCP/多模型/策略会污染 `agenthost` 的依赖方向，且要重写已验证的 Rust 逻辑 |
| 用 GDScript 写工具热路径 | 违反 AGENTS §2.6；工具分发、参数校验、场景操作继续用 C++ |
| 在引擎里执行任意 shell | 会把“文件编辑”升级成“任意命令执行”；构建/测试留在外部 `tools/self-dev.py` |
| 一次性大爆炸重写 114 个工具 | 现有 P5 366/0、T3 138/0、game 79/0 是资产，采用绞杀者式迁移 |

## 3. 现状基线（P14，真机）

| 指标 | 当前值 | 来源 |
|---|---|---|
| 工具规格 | 114 个 / 310 参数 | `specs/tools/*.toml` |
| 启动档可见 | 只读 33 / 写档 96 / 危险档 108 / full 编辑器 110 | `hello` / `tools.list` |
| 真机回归 | P5 366/0、T3 138/0、P1 96/0、game 79/0 | `tests/integration` |
| 全链路 RTT | p50 1.993 ms / p99 2.590 ms | `docs/08` §2.2 |
| 分发耗时 | p50 31 µs / p99 63 µs | `docs/08` §2.2 |
| 空闲帧预算 | p50 1 µs / p95 3 µs / max 55 µs | `docs/08` §2.3 |
| 内存 | 模块自身 ≤ 16 MB 预算 | `docs/08` §2 |

结论：**协议和 C++ 分发已经不慢，真正的下一段收益在“减少往返、减少 UI 重排、减少 JSON 编组、让编辑操作一次成型”**。

## 4. 目标架构

```
┌──────────────────────────────────────────────────────────────┐
│ Godot Editor（C++ 模块，原生 Control）                        │
│                                                              │
│  ui/workbench/                                               │
│   ├── AgentWorkbench   聊天 / 工具轨迹 / Diff / Problems      │
│   ├── DiffView         CodeEdit 只读，按行高亮增删            │
│   └── ProblemsView     script.check / 场景加载错误            │
│                                                              │
│  workspace/（新）                                             │
│   ├── WorkspaceIndex   res:// 文件索引、类型过滤、符号索引     │
│   ├── CodeService      原子写、统一 Diff、hash/mtime 冲突检测  │
│   └── Diagnostics      GDScript parse/analyze、资源加载错误    │
│                                                              │
│  dispatch/（重构）                                            │
│   ├── ToolRegistry v2 预编译 schema、StringName 查找           │
│   ├── ToolExecutor    引擎内直调 Variant；外部仍走 JSON-RPC    │
│   └── LlmLoop         SSE 在 IO 线程，工具执行回主线程         │
│                                                              │
│  scene/ + undo/        现有 UndoRedo / HandleTable 不动        │
└───────────────┬──────────────────────────────────────────────┘
                │ 可选：JSON-RPC / MCP
┌───────────────▼──────────────────────────────────────────────┐
│ Rust control-plane（保留）                                    │
│  MCP server / 多模型 / 策略 / 外部 agent 编排                 │
└──────────────────────────────────────────────────────────────┘
```

“原生”落在四件事上：

1. 界面是 Godot 的 `EditorDock` / `Control` / `CodeEdit`，不是 WebView；
2. 编辑器内工具调用是 C++ 函数直调，不序列化成 JSON 再解析；
3. 场景改动走 `EditorUndoRedoManager`，不裸 `set()`；
4. 文件索引、脚本诊断复用 `EditorFileSystem` / `GDScriptParser` / `GDScriptAnalyzer`。

## 5. 五个重构支柱

### 5.1 Tool ABI v2：少一次编组

现状：工具入口收 `Dictionary`，参数逐项 `String` 查找，`ToolDef` 每次导出 schema 都要拼 JSON。
目标：

- `ToolDef` 注册时预计算 `StringName` 参数名、JSON Schema 字符串、参数数量；
- 新增 `ToolCall` / `ToolResult` 轻量结构，内部路径直接传 `Variant`；
- 编辑器面板调用走 `ToolExecutor::invoke_direct()`，不经过 `tools.call` 的 JSON 信封；
- 外部 peer 仍走现有 `tools.call`，协议、能力位、确认门、撤销语义不变；
- `tools.list` 只做一次快照，ETag 已经能短路，不重复拼 schema。

验收：`dispatch_us` p50 ≤ 30 µs、p99 ≤ 150 µs；现有 114 工具的参数错误码不变。

### 5.2 Workspace / CodeService：能可靠写代码

不是再加一个 `fs.write`，而是把“改代码”做成可预览、可冲突检测、可回滚的原子操作：

- `WorkspaceIndex`：`res://` 文件树、扩展名分类、大小/修改时间；只读索引可在 worker 线程构建，主线程只发布快照；
- `CodeService`：
  - 读文件保留 BOM/换行风格；
  - 统一 Diff 解析（多 hunk），先校验再写；
  - 写入前比对 `mtime + sha256`，文件被用户改过就回 `conflict`，不覆盖；
  - 临时文件 + 原子替换；
  - 写后调用 `EditorFileSystem::scan()` / `ResourceLoader` 失效，避免 §7.65 的旧缓存；
- `Diagnostics`：GDScript 复用现有 `script.check` 的 parser/analyzer；场景/资源加载错误单独归类；
- 新工具只补真正缺的，不复制现有：
  - `workspace.files`（只读，`fs.read`）
  - `script.apply_patch`（统一 Diff，`fs.write`，确认门 + `dry_run`）
  - `workspace.symbols`（只读，`script.read`，后续）
  - `editor.open_script`（打开 ScriptEditor 并定位行；UI 点击也走同一服务）

现有 `fs.read/write`、`script.create/patch/check/test_run`、`resource.*`、`scene.*` 保留。

### 5.3 原生 Workbench UI：人能看到 agent 在干什么

当前 `AgentDock` 只有端点、最近调用、事件流和一个 prompt 输入框。目标：

- `AgentWorkbench` 用 `HSplitContainer`：
  - 左：对话 + 工具轨迹（可折叠）；
  - 右：Diff / Problems / 文件预览；
- `DiffView` 用只读 `CodeEdit` 显示增删行，提供“接受 / 拒绝 / 打开文件”；
- `ProblemsView` 显示 `script.check` 的结构化错误（文件、行、列、错误码、原文）；
- 点击工具轨迹里的文件路径 → `EditorInterface::edit_script()` 打开对应脚本并定位行；
- UI 只消费快照/信号，不直接 include `dispatch/` 或 `event/` 内部；刷新合并到 10–20 Hz，流式 token 不逐字重排整棵 UI；
- 旧 dock 保留一个版本，用 `--agent-workbench` 开关切换，出问题可回退。

### 5.4 LLM 网络离开主线程

现状 `llm_tick()` 每帧在主线程推 HTTP/SSE；模型流式输出时主线程会承担网络轮询和字符串拼接。
目标：

- `HTTPClient` / SSE 读取、分片拼接、tool_call JSON 解析放到 IO 线程；
- 只把“完整事件”（文本增量、工具调用完成、错误）投递到主线程；
- 主线程只做工具执行和下一轮请求组装；
- 每轮复用连接，避免每步重新 TLS 握手；
- 流式 UI 文本按 30–60 Hz 合并刷新，不逐 token 重建 `RichTextLabel`。

验收：流式输出时编辑器主线程单帧额外开销 ≤ 1 ms；空闲帧预算不退化。

### 5.5 自开发：外部构建，明确重启

agent 可以改 `agenthost` 的 C++ 源码，但运行中的编辑器不能替换自己：

1. 改源码；
2. 外部 `scons` 编译到新的编辑器二进制；
3. 关闭旧编辑器（`taskkill /T` 清派生进程）；
4. 启动新二进制；
5. 跑 `tools/self-dev.py check` + 真机回归。

`tools/self-dev.py` 继续做机械闸门；不把 `scons`/`cargo` 塞进引擎主循环。
“能写自己的代码”是源码级闭环，不是进程内自我改写。

## 6. 分阶段与验收

| 阶段 | 内容 | 用户可见变化 | 验收 |
|---|---|---|---|
| P15 | 基线、`workspace/` 骨架、性能基准脚本 | 无 | 114 工具全绿；基准可重复 |
| P16 | `CodeService` + `script.apply_patch` + 打开脚本 | agent 能安全改项目代码 | 冲突/回滚/编码测试；P5 新增用例 |
| P17 | `AgentWorkbench` v1（聊天/轨迹/Diff/Problems） | 编辑器内完整工作台 | UI 冒烟 + 截图 + 不阻塞主线程 |
| P18 | Tool ABI v2 + 直调路径 | 工具调用更快 | dispatch p50 ≤30 µs、p99 ≤150 µs |
| P19 | LLM IO 线程 + 流式合并 | 模型输出不卡编辑器 | 主线程 ≤1 ms/帧；RTT p99 ≤5 ms |
| P20 | 自开发构建/重启流程 | agent 能改自身 C++ 并重启 | 外部构建 + 重启 + 全回归 |

每个阶段都必须满足：

- 现有 114 个工具名、参数、能力位、错误码不破坏；
- `UndoRedo` 覆盖率不下降；
- `tools/check-layout.py`、`gen-protocol.py --check`、`gen-schema.py --check` 通过；
- 真机 P5 / T3 / P1 / game 至少跑对应受影响组；
- 性能结论必须给口径、样本、环境和前后对比，禁止只报“更快了”。

## 7. 风险与边界

| 风险 | 处理 |
|---|---|
| 原生 UI 代码量大、容易把业务塞进界面 | UI 只发信号/收快照，业务留在 `workspace/` 与 `dispatch/` |
| `ScriptEditor` 内部 API 不稳定 | 只依赖 `EditorInterface::edit_script()` 与 `ScriptEditor::get_current_editor()` 的公开面，不直接摸内部容器 |
| C# 没有原生 parser | 第一阶段只承诺 GDScript；C# 通过外部 `dotnet`/Roslyn 适配，单独验收 |
| 改文件后资源缓存仍旧 | 写后比对磁盘源文本，必要时 `CACHE_MODE_IGNORE` 重载（§7.65） |
| 运行中重编译锁 `.exe` | 外部构建 + 重启；不承诺热替换 |
| LLM 往返仍占大头 | 优化目标是“减少往返次数”和“不卡主线程”，不宣称消除模型延迟 |

## 8. 下一步

先做 **P15**，不改用户可见行为：

1. 新增 `engine/modules/agenthost/workspace/` 骨架与 README 头部；
2. 加 `benchmarks/b5_workbench.py`（工具直调 / 文件索引 / Diff 解析的基线）；
3. 把本文件登记进 `docs/INDEX.md`，更新 `HANDOFF.md` 的下一步；
4. 跑 `tools/check-layout.py`、`self-dev.py check`，确认 114 工具无回归。

P15 通过后再决定 P16 是否先做 `script.apply_patch` 还是先做 Workbench UI。
