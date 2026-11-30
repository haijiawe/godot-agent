# v2 计划：原生 Agent 工作台

> 状态：**G0 最小闭环已完成，历史验收 10/10；当前主机负载下 1 MB patch p50 超 30 ms 门限，见 HANDOFF；G1 内核已实现并验收（L1 5 组 / 108 断言 + L2 32 + L3 79）；G2 patch 边界、`workspace.search`、`workspace.diagnostics`、CodeService `workspace.symbols` 与 Git 检查点切片已实现并验收（103 项真机），C6 游戏进程 3 档 × 20 断言连续 3 次通过，G3a 场景批量修改/Undo/Redo、`scene.open/save`、节点句柄（含 4096 上限）、按 `UndoRedo` 历史隔离的 `scene_version/base_version`、信号连接与参数签名校验、节点组与场景实例化已通过 187 项真机；G3b 资源句柄/属性/保存/挂载与异步导入（含 8 路径批量导入确认门）已通过 102 项真机；工具契约已收口到 `specs/` 生成器**。
> 目标不是把 P14 改得更复杂，而是用干净架构做一版真正能开发游戏的
> 原生 agent。旧仓库保留为 v1 参考，不在旧工具面上继续堆补丁。G1 证据见 [05-g1-acceptance.md](05-g1-acceptance.md)，
> G2 切片证据见 [06-g2-patch-acceptance.md](06-g2-patch-acceptance.md)，G3 场景与资源切片见 [07-g3-scene.md](07-g3-scene.md)。

## 1. 结论

- **核心语言选 C++**：引擎模块、原生 UI、工具执行、场景/资源操作、LLM 本地循环。
- **Rust 只做可选控制面**：MCP、多模型、外部 agent 编排；不进入引擎热路径。
- **Python 只做工程工具**：生成器、检查器、打包、真机测试驱动。
- **GDScript 只做用户项目脚本**：不写工具热路径。
- **内部调用不走 JSON**：`ToolCall` / `ToolResult` 直接传 `Variant`；JSON-RPC 只做外部适配。
- **“操控一切”按能力面定义**：场景、资源、编辑器、运行时、项目文件、Git 检查点；
  不做任意 shell、任意进程、任意内存写入、反作弊绕过。

## 2. 产品目标

在 Godot 编辑器里，agent 能完成一条真实开发闭环：

```text
理解项目 → 计划 → 改代码 → 诊断 → 运行游戏 → 看日志/截图 → 修复 → 再运行
```

必须能：

- 生成场景、节点、脚本、资源、材质、动画、TileMap/GridMap 数据；
- 修改现有代码，带 Diff 预览、冲突检测、接受/拒绝；
- 运行游戏、注入输入、控制时间、截图、读日志；
- 改场景/资源后 `Undo/Redo` 有效；
- 每次危险修改前有 Git 检查点，失败可恢复；
- 在编辑器内看到 agent 在做什么，而不是只看一个端口。

## 3. “操控一切”的准确边界

“一切”不能是无限权限。v2 把它定义成 **六个可控面 + 一条游戏命令桥**：

| 控制面 | 能做什么 | 约束 |
|---|---|---|
| 场景 | 查询/创建/删除/重挂/属性/信号/组/实例化/保存 | 全部走 `UndoRedo`；路径沙箱 |
| 资源 | 创建/加载/读属性/写属性/保存/重导入 | 句柄租约；不覆盖未确认文件 |
| 编辑器 | 打开脚本、定位行、选中、撤销/重做、主屏幕/面板 | 只在编辑器进程；`editor.*` 能力位 |
| 运行时 | 起停游戏、时间缩放/冻结、输入注入、截图、日志 | 只在游戏进程或明确危险档 |
| 工作区 | 读/搜/统一 Diff/多文件 patch/诊断/Git 检查点 | `fs.write` + 确认门 + 冲突检测 |
| 游戏命令 | 调用游戏自己注册的命令 | 游戏显式注册；不反射任意方法 |

**游戏命令桥**是“在游戏里操控一切”的正解：游戏作者注册 `agent_commands`（名称、参数 schema、
处理函数），agent 只能调用注册过的命令；没有注册的东西不可见。这样既能控制游戏逻辑，
又不会把“任意方法调用/任意内存写”下放给模型。

明确不做：

- 任意 shell / 任意进程启动；
- 读写凭据、token、系统目录；
- 绕过反作弊、修改在线游戏对手状态；
- 用 `engine.classdb.call` 这种 full 档逃生口替代日常工具；
- 运行中的编辑器热替换自己的 C++ 二进制。

## 4. 语言选型

| 层 | 语言 | 为什么 |
|---|---|---|
| 引擎模块 / UI / 工具 / LLM 本地循环 | **C++（跟随 Godot 4.8 标准，当前 C++17）** | 唯一能直接碰 `EditorInterface`、`UndoRedo`、`SceneTree`、`EditorFileSystem` 的语言；无 GDExtension 编组；性能和生命周期可控 |
| 外部 MCP / 多模型 / 策略 | **Rust** | 内存安全、异步生态、单二进制；只做可选侧车，失败不影响编辑器 |
| 生成器 / 检查 / 打包 / 真机测试 | **Python** | 仓库已有工具链；标准库即可；跨平台；不进入运行时 |
| 用户项目脚本 | **GDScript**（后续 C#/shader） | Godot 原生工作流；只作为被编辑/被运行的对象，不作为 agent 热路径 |
| 协议 | **JSON-RPC 2.0** | 外部兼容；内部不用 |

一句话：**C++ 做引擎内的“手”，Rust 做外部“脑”的可选适配，Python 做工程“尺子”，
GDScript 做用户“作品”。**

## 5. 目标架构

```text
Godot Editor（C++ 模块，原生）
├── core/          会话、能力位、预算、事件、任务状态
├── execute/       ToolRegistry、ToolCall/ToolResult、Undo 接缝
├── workspace/     文件索引、CodeService、Diff、诊断、Git 检查点
├── scene/         场景查询/批量修改、句柄、UndoRedo
├── runtime/       起停游戏、输入、时间、截图、日志、游戏命令桥
├── llm/           Provider 适配、SSE、上下文、工具调用解析
├── ui/            原生 Workbench：聊天/轨迹/Diff/Problems
└── protocol/      可选 JSON-RPC / MCP 适配

Rust control-plane（可选，不进入热路径）
└── MCP / 多模型 / 外部 agent 编排
```

线程：

- 主线程：所有场景/资源/编辑器状态；
- IO 线程：socket、SSE、协议解析；
- Worker：只读文件索引、纯数据 diff、token 估算；
- 跨线程只投递完整事件，不投递裸 `Object*`。

## 6. 工具面：目标 24 个高层工具（G0 先做 5 个）

v1 的 114 个低层工具不再照搬。v2 用“少工具 + 批量操作 + 明确返回”减少 LLM 往返：

| 域 | 工具 | 关键返回 |
|---|---|---|
| workspace | `workspace.read` / `search` / `apply_patch` / `diagnostics` | 文件、匹配、Diff 结果、结构化错误 |
| scene | `scene.query` / `mutate` / `open` / `save` | 节点快照、操作结果、undo_seq |
| resource | `resource.query` / `mutate` / `save` / `release` / `import` / `import_status` | 资源属性、句柄、导入任务 |
| runtime | `runtime.run` / `stop` / `input` / `capture` / `command` | 运行状态、日志、截图、命令结果 |
| editor | `editor.open` / `selection` / `undo` | 打开位置、选中、撤销结果 |
| git | `git.checkpoint` / `diff` / `restore` | 检查点 id、Diff、恢复结果 |
| task | `task.plan` / `status` | 计划、步骤状态、失败原因 |

设计规则：

- 读工具和写工具分开；写工具必须 `dry_run` + `confirm`（不可撤销时）；
- `scene.mutate` 接受操作数组，一次完成多节点修改；
- `workspace.apply_patch` 接受统一 Diff，一次改多文件；
- `runtime.run` 一次返回启动、日志尾部、错误、截图引用，不让模型轮询；
- 所有返回带 `truncated` / `next_cursor`，不静默截断。

## 7. Agent 循环

```text
任务
 → 收集上下文（项目索引、场景、脚本、日志）
 → 计划（步骤 + 风险 + 验收）
 → 执行工具（可批量）
 → 检查（diagnostics / 运行 / 截图）
 → 失败修复（同一错误第二次换策略）
 → Git 检查点 / 回滚
 → 交付
```

上下文管理：

- `WorkspaceIndex` 提供文件、符号、场景、资源的结构化摘要；
- 工具结果只回必要字段，长文本分页；
- 工具轨迹保留最近 N 条，失败原因单独存；
- 任务状态由 `task.plan/status` 持久化，不靠模型记忆。

## 8. 性能预算

| 指标 | 目标 |
|---|---|
| 工具分发 | p50 ≤30 µs，p99 ≤150 µs |
| 全链路 RTT | p99 ≤20 ms（本机 runtime 端点，单帧轮询） |
| 流式输出时主线程 | ≤1 ms/帧 |
| 空闲帧额外开销 | p50 ≤20 µs，max ≤100 µs |
| 1 MB 文件 patch | ≤30 ms |
| 模块内存 | ≤16 MB |
| 场景查询 1000 节点 | p50 ≤5 ms，p99 ≤8 ms（热缓存；冷加载单列） |

实现手段：C++ 直调、预编译 schema、`StringName` 参数查找、批量工具、IO 线程 SSE、
UI 合并刷新、文件索引缓存、场景快照增量更新。

## 9. 分阶段

| 阶段 | 目标 | 验收 |
|---|---|---|
| G0 走通 | 空项目 + 原生 Dock + 5 个工具 + 一个真实任务 | 生成 Player 场景/脚本、运行、截图 |
| G1 内核 | 会话、能力位、Tool ABI、确认门、取消/超时、审计 | L1 5 组 / 108 断言 + L2 假服务端 32 + L3 真机 79 通过；C6 游戏进程三档 × 20 断言通过（见 05 §5.1） |
| G2 代码闭环 | Workspace + CodeService + Diff + 诊断 + Git 检查点 | **工作区切片完成**：patch update/delete、`base_hashes`、批量原子性、幂等重放、W6 回滚 + `workspace.search`（text/regex/symbol、过滤、上下文、游标分页）+ `workspace.diagnostics`（parser + analyzer、10 项真机）+ CodeService `workspace.symbols`（AST 符号索引、过滤/分页/缓存，18 项）+ `git.checkpoint/restore`（17 项真机、W9），合计 103 项真机连续 3 次通过；`specs/` 生成器（G2 时 10 工具 / 12 能力位；当前 18 工具） |
| G3 场景/资源 | 批量查询/修改、Undo/Redo、资源生命周期 | **G3a + G3b 核心完成**：`scene.mutate`、`scene.open/save`、节点句柄租约、按 `UndoRedo` 历史隔离的 `scene_version/base_version` 乐观并发、信号连接与参数签名校验、节点组与场景实例化 187 项真机；批量 delete 动态确认门已覆盖；`resource.query/mutate/save/release` 的资源句柄租约、强引用、创建/改属性、保存、挂载与重开，以及 `resource.import/import_status` 的异步队列、8 路径批量导入确认门、失败恢复与 S8，共 102 项真机；独立 `stale_handle` 已覆盖节点与资源 |
| G4 游戏控制 | 起停、输入、时间、截图、日志、游戏命令桥 | 游戏模式真机；命令未注册不可见 |
| G5 Agent 循环 | LLM 流式、工具调用、上下文、失败修复 | 10 个真实任务 ≥9 成功 |
| G6 Workbench | 聊天/轨迹/Diff/Problems/文件跳转 | UI 不阻塞；Diff 可接受/拒绝 |
| G7 外部与发布 | 可选 Rust MCP、打包、CI、基准 | 外部客户端可连；包可拷走 |

每个阶段必须过：

- G0/G1 的契约测试与假服务端测试；G7 再补外部协议兼容测试；
- 目录规则；协议生成物、工具契约生成物（`tools/gen-tool-specs.py --check`，已生效）；
- v1 回归仅作行为参考；v2 按本阶段新建对应的 P5/T3/game 等价套件，不直接复用 v1 断言；
- 性能基准前后对比；
- 无静默覆盖用户文件、无未撤销场景修改。

## 10. 仓库与迁移

旧仓库：

- `main` 保留 P14，打 tag `v1-final`；
- 不再往 114 工具面上加新功能，只修安全问题。

v2：

- **已决定：同一仓库的 orphan `v2` 分支，不新建独立仓库，不把 v1 历史拖进来**；
  这样 GitHub 备份、Issue 和发布入口保持一个，v2 的提交仍然从干净根开始；
- 从 v1 **参考并移植**，不直接依赖 v1 的目录或运行产物：`undo/`、`handle/`、`metrics/`、
  `event/`、`io/` 的编解码思路、`tests/integration` 方法、`tools/self-dev.py`、`package.py`；
- 不照搬：114 工具注册表、旧 AgentDock、重复的 `fs/script` 工具边界、366 条 P5 断言。

## 11. 不能保证零问题，但保证早暴露

“不要后面又出现啥问题”不能靠口头承诺，靠硬门：

- 每个写操作有 `dry_run`；
- 场景/资源改动必须 `UndoRedo`；
- 代码修改必须 `mtime + sha256` 冲突检测；
- 危险操作必须确认门；
- 每次提交跑 `self-dev.py check`；
- 每个阶段跑真机回归和基准；
- 失败就回退到上一个 Git 检查点，不把“部分成功”写成“完成”。

## 12. 第一步

G0 只做**最小纵向切片**：

1. 空 Godot 项目 + C++ 模块 + 原生 Dock；
2. 5 个工具：`workspace.read`、`workspace.apply_patch`、`workspace.diagnostics`、
   `scene.query`（带可选 `scene_path`，可在不打开编辑器场景的情况下读取刚生成的 `.tscn`）、
   `runtime.run`（G0 只做 smoke：启动、等 ready、截图、收尸）；
3. 一个任务：生成 `Player` 场景 + 移动脚本 → 运行 → 截图；
4. 记录 dispatch、RTT、UI 帧、patch 耗时。

G0 通过后再扩工具面。先证明“能生成、能改、能跑、能看”，再谈“操控一切”。
