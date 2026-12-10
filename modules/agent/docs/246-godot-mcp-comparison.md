# Godot MCP 生态对比（2026-12-08）

> 文中“124 个工具”为审计时快照；当前 121（新增 `project.setting`、`shader.*` 三件，`agent.list` 已并入 `agent.team status`，`logs.file` 已并入 `logs.query source=file`）。结论与差距分析不变。

## 0. 结论

1. **Godot 没有官方 MCP server。** 当前 Godot Asset Library 列出的 MCP 条目均标为 `Community`；NPGameDev 的 README 也明确写了“not affiliated with or endorsed by the Godot Foundation”。官方资产库收录不等于官方产品。
2. **现有 Godot MCP 与我们的 Agent 不是同一类东西。** 它们是“把 Godot 工具暴露给 Claude Code / Cursor 等外部客户端的 MCP server”；我们是“引擎内自带 Agent 循环、Workbench、审批、团队和任务证据链的产品”。
3. **不建议用任一 MCP 替换现有工具层。** 那会把 C++ 进程内调用改成 Node/Python 侧车，丢掉 UndoRedo 事务、能力分级、审批、任务验证和单安装包分发。
4. **值得借鉴的是交互与上下文工程，不是架构。** 优先级最高的是：可选 MCP 适配层、工具分组/按需发现、GDScript 扩展 API、LSP 级代码智能、运行时截图统计（`stats` 已补）。

## 1. 观察对象

源码已拉到本机 `%TEMP%\godot-mcp-compare\`，仅做源码审计，未把各插件安装进 Godot 运行。

| 项目 | 形态 | 通信 | 工具面（自述） | 运行时能力 | 许可 |
|---|---|---|---|---|---|
| [Coding-Solo/godot-mcp](https://github.com/Coding-Solo/godot-mcp) `1209744` | Node/TypeScript MCP server；调用 Godot CLI 和一份 `godot_operations.gd` | MCP stdio → 子进程 | 14 个工具 | 启动/停止项目、读调试输出；无实时编辑器操控 | MIT |
| [NPGameDev/godot-mcp-toolkit](https://github.com/NPGameDev/godot-mcp-toolkit) `3ae2d2d` + [server](https://github.com/NPGameDev/godot-mcp-server) `331fead` | GDScript 编辑器插件 + Node MCP bridge；Editor/Runtime 双通道 | MCP stdio → localhost WebSocket | 113 个工具 / 150+ 操作 / 28 个按需组 | `game_start`、`runtime_screenshot`、`input_simulate`、`execute_code`、断点/日志 | MIT |
| [bebabinlarsson-blip/Godot-MCP](https://github.com/bebabinlarsson-blip/Godot-MCP) `ca83a58` | 两个 GDScript 插件 + Python MCP bridge；纯引擎内执行 | MCP → localhost HTTP/WS | 81 个工具族（59 个 domain handler）/ 1,820+ 操作 | `game_manage`、截图、输入、`omni_eval` 任意 GDScript、反射 | MIT |
| [Erodenn/godot-mcp-runtime](https://github.com/Erodenn/godot-mcp-runtime) `3b8a4f3` | Node/TypeScript MCP server；运行时临时注入 autoload，结束清理 | MCP stdio → 游戏内 TCP bridge | 43 个工具 | 截图（含像素统计/空帧判定）、输入、UI 枚举、实时脚本、Profiler、多项目会话 | MIT |
| 本仓库 v2 | C++ 引擎模块 + 原生 Workbench；外部 NDJSON 是可选入口 | 进程内 `Variant` 分发；外部 NDJSON | 121 个工具 / 12 个能力位（审计时 124） | 19 个 `runtime.*`，含 `playtest.run` 确定性断言 | 本仓库 |

工具数不能直接横比：NPGameDev 把相关动作收进一个工具的 `action`，Benjiarml 按“工具族 × 操作”计数，我们也是“工具 + action”混合。关键差异在进程模型和产品层。

生态里还有 `godot-mcp-bridge`（185 工具、默认只加载 35 个、GUT/UI 测试）、Godot-MCP C#/云端版等；本文只取四种有代表性的实现，不追求穷举。

## 2. 架构差异

| 维度 | Coding-Solo | NPGameDev | Benjiarml | Erodenn | 本仓库 |
|---|---|---|---|---|---|
| 是否有实时编辑器控制 | 无（只能启动） | 有，插件 | 有，插件 | 无（headless） | 有，引擎内 |
| 场景编辑路径 | 子进程跑 GDScript | 编辑器内调用 | 编辑器内调用 | 子进程 headless | 编辑器内 C++ 直调 |
| 运行时游戏控制 | 仅启动/日志 | 有独立 Runtime 通道 | 有 | 有，临时 autoload | 有，`runtime.*` |
| 撤销事务 | 无 | 编辑器内操作，声明支持 undo 交错 | 声明 undo/redo | 无（文件写） | 强制 `UndoRedo`，可验证 |
| 权限模型 | 无 | read-only + 工具注解 + token | read-only/路径限制/隧道告警 | 每项目一次确认 | T1/T2/T3 + 确认门 + 角色白名单 |
| 上下文控制 | 14 个工具，天然小 | `discover_tools` 按需加载 28 组 | 81 族全量暴露为主 | 43 个工具 | 126 个 + 角色/family 过滤 |
| 扩展性 | 改源码 | GDScript 注册自定义工具，热重载 | 有 custom tool 入口 | 改源码 | 目前需改 C++ 重新编译 |
| 运行依赖 | Node 18+ | Node 22+ | Python 3.11–3.14 + uv | Node 20+ | 无额外运行时 |
| 分发形态 | npm + Godot | 插件 zip + npm bridge | 插件 zip + wheel/uvx | npm | 引擎模块/安装包 |

最重要的两点：

- **MCP 是外部客户端的协议，不是 Agent 产品。** 它解决“Claude Code 怎么调 Godot”，不解决“编辑器里谁来规划、审批、验证、记住任务”。
- **进程内 C++ 是性能与事务边界。** 子进程/侧车方案每次操作要跨进程、序列化、再回读；我们的场景改动可以直接进 `UndoRedo`，错误可以在同一事务里回滚。

## 3. 能力对照

`有` = 源码/文档明确覆盖；`部分` = 有相近能力但不等价；`无` = 未看到。

| 能力 | Coding-Solo | NPGameDev | Benjiarml | Erodenn | 本仓库 |
|---|---|---|---|---|---|
| 标准 MCP 客户端接入 | 有 | 有 | 有 | 有 | 无（NDJSON） |
| 场景/节点语义编辑 | 部分 | 有 | 有 | 有（headless） | 有 |
| 脚本读写/补丁 | 部分 | 有 | 有 | 有 | 有 |
| GDScript LSP（诊断/定义/引用/补全） | 无 | 有 | 部分 | 部分（validate） | 部分（AST 诊断/符号，无 LSP 语义） |
| 资源/导入/依赖 | 部分 | 有 | 有 | 有 | 有 |
| 动画/AnimationTree | 无 | 有 | 有 | 无 | 有 |
| TileMap/GridMap | 部分 | 有 | 有 | 无 | 有 |
| 音频/材质/Shader | 无 | 有 | 有 | 无 | 有 |
| 3D/网格/程序化几何 | 部分 | 有 | 有 | 无 | 有 |
| 编辑器 UI 查询/操作/截图 | 无 | 有 | 有 | 无 | 有 |
| 运行时输入/UI/截图 | 无 | 有 | 有 | 有 | 有 |
| 运行时任意 GDScript | 无 | `execute_code` | `omni_eval` | `run_script` | `runtime.script`（debug + T3） |
| 运行时 Profiler | 无 | 部分（断点/日志） | 有 | 有 | 有 `runtime.profile` |
| 截图空帧/像素统计 | 无 | 无 | 无 | 有 | 有（`stats`/`likely_blank` + 单点取色） |
| 多项目并行 | 无 | 有（实例 registry） | 无 | 有 | 单编辑器会话 |
| 工具按需发现 | 无 | 有 | 无 | 无 | 无（有角色过滤） |
| 自定义工具扩展 | 无 | 有（GDScript 热重载） | 有 custom 入口 | 无 | 无（C++ 重编译） |
| 任务计划/验收/证据链 | 无 | 无 | 无 | 无 | 有 |
| 团队角色/父子代理 | 无 | 无 | 无 | 无 | 有 |
| 强制 UndoRedo | 无 | 部分/声明 | 有 | 无 | 有 |
| 单安装包、无 Node/Python | 无 | 无 | 无 | 无 | 有 |

## 4. 它们比我们强的地方

### 4.1 标准 MCP 互操作

四家都能直接被 Claude Code、Cursor、Windsurf 等客户端当 MCP server 用。我们的外部入口是私有 NDJSON，不是 MCP；外部客户端要接我们，必须另写适配器。

### 4.2 按需工具发现

NPGameDev 的启动面约 8,800 tokens，28 个组通过 `discover_tools` 按需展开。我们 121 个工具虽然有角色/family 过滤，但没有“先给 30 个，模型需要时再取”的机制；全量暴露时 schema 会占上下文。

### 4.3 GDScript 扩展 API

NPGameDev 允许项目用 GDScript 注册自定义 MCP 工具，热重载后 agent 看到的样子和内置工具一样。我们目前加一个工具要改 C++、重生成 specs、重编译；这挡住了项目级扩展。

### 4.4 LSP 级代码智能

NPGameDev 直接接 Godot 的 GDScript LSP：诊断、符号、hover、补全、定义、引用。我们只有 `workspace.diagnostics`（静态解析）和 `workspace.symbols`（AST 索引），没有跨文件语义引用。

### 4.5 运行时截图的“可信度”

Erodenn 的 `take_screenshot` 返回全图像素统计和 `likelyBlank`，还支持背景模式、多项目会话、独立 `render_movie` 渲染检查。我们的 `runtime.capture` 原来只有 `sample_x/sample_y` 单点取色；G251 已补 `stats`（抽样点、非空比例、颜色数、平均亮度）与 `likely_blank`，仍没有帧间差异判定。

### 4.6 覆盖面与细分领域

Benjiarml 的 81 族/1,820+ 操作覆盖了许多我们没做的细分：字体、主题、Shader 全局、CSG、关节、遮挡、Parallax、对话/FSM、PCK、录制回放等。这些不是每个项目都需要，但说明“语义工具 + 反射 + 任意 GDScript”能把长尾吃得很深。

## 5. 我们比它们强的地方

1. **没有第二进程。** 工具分发是 C++ 直调，场景/资源句柄、`UndoRedo`、确认门都在同一个进程里；不用装 Node/Python，不用维护 WebSocket 桥。
2. **是 Agent，不只是工具。** Workbench 会话、聊天、计划/执行/验证、审批收件箱、团队角色、父子代理、预算/成本/trace，这些 MCP server 都没有。
3. **任务证据链。** `playtest.run` 的 `command.expect` 对游戏命令做确定性断言，成功调用进入 `task.plan` 步骤 evidence，再由 `task.verify` 收口。MCP 侧的 `input_simulate` + 截图通常停在“看到画面”，没有“这条验收是否通过”的结构化结论。
4. **权限与事务是硬约束。** T1/T2/T3、`confirmation_required`、角色 allow/deny、`UndoRedo` 是工具层强制的；多数 MCP 工具只做 read-only 注解或一次确认。
5. **分发简单。** 一个引擎模块/安装包，不依赖 npm、uv、Python 或外部 server 版本协商。

## 6. 建议：不替换，补三层

### P1：可选 MCP 适配层（推荐先做）

在现有外部 NDJSON 桥之上加一个薄 MCP server，不动机器内 C++：

- 暴露只读工具子集 + 显式写工具；默认 read-only。
- 复用现有 capability/role 过滤和确认门；MCP 侧只做协议转换，不复制业务逻辑。
- 先支持 `tools/list`、`tools/call`，不做 prompts/resources。
- 目标：Claude Code / Cursor 能用我们的 `scene.query`、`playtest.run`、`task.*`，而不是让用户二选一。

这比“把整个 Agent 改成 MCP server”便宜得多，也不会把 Node/Python 塞进运行时。

### P1：工具分组 + 按需发现

- 把 121 个工具按场景、资源、运行时、动画、UI、任务等分组。
- 启动只暴露核心组；加一个 `discover_tools(group|query)` 元工具，模型需要时展开。
- 复用现有 family 过滤，不新建第二套权限系统。
- 验收口径：启动 schema token 数、首次任务工具命中率、`tools.list` 可见性。

### P2：GDScript 扩展 API

- 允许项目在 `.agent/tools/*.gd` 注册工具，声明 `name/capability/tier/params`。
- 热重载；执行入口仍走现有 capability/confirm/UndoRedo 管线。
- 先只支持项目内工具，不支持任意远程包；默认关闭，需显式开启。
- 这是生态价值最高、但安全评审最重的一项，放在 MCP 适配层之后。

### P2：LSP 与运行时可信度

- `workspace.diagnostics` 增加 LSP 后端：诊断、定义、引用、补全；AST 索引保留为离线回退。
- `runtime.capture` 已增加 `stats`（非空像素比例、颜色数、平均亮度）和 `likely_blank`，避免“截图成功但画面全黑”被当成验收通过；帧间差异仍未做。
- LSP 后端仍是待补项，`stats` 已关闭运行时可信度的主要缺口。

### P3：细分资产与场景 Diff

- 借鉴 `scene_diff`、`asset_get_dependencies`、程序化占位纹理/音效。
- 这些是长尾能力，等有真实项目需求再做，不为了“工具数量”堆。

## 7. 不建议照搬

- **不要把 Node/Python 侧车作为核心运行时。** 会丢掉进程内句柄、UndoRedo 事务和单安装包；MCP 只适合做外部适配层。
- **不要一次暴露 1,820 个操作。** 上下文、权限、测试面都会爆炸；应分组、按需、带 capability。
- **不要绕过 UndoRedo 直接写场景文件。** 这是本仓库的硬规则，也是与多数 MCP 工具最大的质量差异。
- **不要默认开公网隧道/云后端。** 本地优先；需要远程时单独做鉴权和审计。

## 8. 证据与边界

- 官方性判断来源：
  - Godot Asset Library 的 MCP 条目均标注 `Community`，例如 [Godot MCP](https://godotengine.org/asset-library/asset/5470)、[Godot Editor MCP](https://godotengine.org/asset-library/asset/5434)、[Godot MCP Toolkit](https://godotengine.org/asset-library/asset/5375)。
  - NPGameDev README 的自述：“This is an independent community project, not affiliated with or endorsed by the Godot Foundation or Anthropic.”
  - 2026-09-30 的生态综述同样写明 Godot 项目本身不发布 MCP server：[Godot MCP: community servers, setup and cautions](https://fenbs.ai/blog/godot-mcp)。
- 本地克隆与提交：
  - `coding-solo` `1209744`（2026-04-16）
  - `npgamedev-toolkit` `3ae2d2d` / `npgamedev-server` `331fead`（2026-11-11）
  - `benjiarml` `ca83a58`（2026-09-26）
  - `erodenn-runtime` `3b8a4f3`（2026-11-13）
- 工具计数来自各自 README、`docs/tool-reference/` 或 `src/tools/*` 的源码枚举；未在本机安装运行这些 MCP server，因此本文只对“架构与工具面”下结论，不对其运行时稳定性背书。
- 本仓库工具面以 `specs/tools/*.toml` 为准：121 个工具、12 个能力位。
