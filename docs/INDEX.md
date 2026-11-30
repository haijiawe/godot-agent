# 文档地图

一篇只讲一件事。编号即阅读顺序，但可以按需跳。

| 编号 | 文件 | 一句话 | 状态 |
|---|---|---|---|
| — | [../README.md](../README.md) | 人入口：这是什么、五分钟上手 | ✅ |
| — | [../AGENTS.md](../AGENTS.md) | agent 入口：硬规则 | ✅ |
| — | [../HANDOFF.md](../HANDOFF.md) | **接手会话的第一份读物**：现状、从哪继续、环境路径、会重复踩的坑 | ✅ |
| 00 | [00-vision.md](00-vision.md) | 要解决的问题、不做什么、怎么算成功 | ✅ |
| 01 | [01-engine-assessment.md](01-engine-assessment.md) | Godot 4.8 体检：真实代码统计数据与结论 | ✅ |
| 02 | [02-strategy.md](02-strategy.md) | 四条路线对比、为什么选这条、怎么迁 | ✅ |
| 03 | [03-tech-stack.md](03-tech-stack.md) | 语言/工具链选型与理由（性能优先） | ✅ |
| 04 | [04-architecture.md](04-architecture.md) | 分层、线程模型、数据流、关键机制 | ✅ |
| 05 | [05-protocol.md](05-protocol.md) | JSON-RPC 2.0 over WebSocket，事件与错误码 | ✅ |
| 06 | [06-tool-surface.md](06-tool-surface.md) | 工具命名、三档抽象、从 ClassDB 自动生成 | ✅ |
| 07 | [07-safety-undo.md](07-safety-undo.md) | 能力位、撤销事务、干跑、回滚、路径沙箱 | ✅ |
| 08 | [08-performance.md](08-performance.md) | 预算表、线程模型、测量方法、热点清单 | ✅ |
| 09 | [09-build-and-verify.md](09-build-and-verify.md) | 构建矩阵、验收命令、故障处理 | ✅ |
| 10 | [10-directory-rules.md](10-directory-rules.md) | **目录规则**：人和 agent 都能执行 | ✅ |
| 11 | [11-roadmap.md](11-roadmap.md) | M0–M7 里程碑与验收标准 | ✅ |
| 12 | [12-glossary.md](12-glossary.md) | **中英术语对照**：英文术语 → 中文名 → 一句话解释 | 已完成 |
| 13 | [13-ui-chinese.md](13-ui-chinese.md) | 编辑器界面中文化：语言开关、TTR 铁律、模块自带译文的接法 | 已完成 |
| 14 | [14-ux-operations.md](14-ux-operations.md) | **UX 操作**：命令层 / 状态层 / 输入注入层的取舍与验收 | 已完成 |
| 15 | [15-release.md](15-release.md) | **打包与升级**：`tools/package.py` 打包检查、`tools/rebase-check.py` 上游 rebase 演练、回滚表 | 已完成 |
| 16 | [16-gotchas.md](16-gotchas.md) | **已踩过的坑（§7.1–§7.63 全文）**：从 `AGENTS.md` 拆出，编号不变；每条都真实发生过一次 | 已完成 |
| 17 | [17-events.md](17-events.md) | **事件流**：9 条事件的字段与信号源、合并与丢弃的确切数字、收不到的情况、怎么调试 | 已完成 |
| 18 | [18-competitive-analysis.md](18-competitive-analysis.md) | **竞品调研**：Godot 的 agent 生态里谁在做什么、我们哪六维领先、哪三处落后、深 fork vs 薄插件的开放问题 | 已完成 |
| 19 | [19-plugin-prototype.md](19-plugin-prototype.md) | **薄插件原型**：可运行的能力位/dry_run 核对，以及插件替代不了 fork 的四件事 | 已完成 |
| 20 | [20-onboarding.md](20-onboarding.md) | **上手流程**：从零起引擎、回放三条任务、失败排查与真人盲测方法 | 已完成 |
| 21 | [21-native-workbench.md](21-native-workbench.md) | **原生 Agent 工作台重构**：目标架构、Tool ABI v2、代码编辑、性能验收与 P15–P20 分期 | 方案 |
| 22 | [22-greenfield-v2.md](22-greenfield-v2.md) | **v2 从零重构**：原生 C++ Agent、约 20 个高层工具、游戏命令桥、性能预算与 G0–G7 | 方案 |
| 23 | [../V2-HANDOFF.md](../V2-HANDOFF.md) | **v2 交接防忘清单**：当前状态、已定决策、G0 下一步、易错点与关键路径 | 执行中 |

## 决策记录（ADR）

| 编号 | 决策 |
|---|---|
| [0001](../adr/0001-fork-not-rewrite.md) | 不重写引擎，只加模块（fork 而非 rewrite） |
| [0002](../adr/0002-gdextension-vs-module.md) | 用引擎模块，不用 GDExtension |
| [0003](../adr/0003-jsonrpc-over-websocket.md) | 线协议 JSON-RPC 2.0 over WebSocket |
| [0004](../adr/0004-rust-control-plane.md) | 控制面用 Rust，引擎侧用 C++，工具脚本用 Python |
| [0005](../adr/0005-event-stream-coalescing.md) | 事件是"合并计数的心跳"，不是变更流 |

## 机器可读契约

| 文件 | 管什么 | 谁校验 |
|---|---|---|
| [specs/layout.toml](../specs/layout.toml) | 目录与文件命名规则 | `tools/check-layout.py` |
| [specs/capabilities.toml](../specs/capabilities.toml) | 能力位定义与默认值 | **无生成器**：代码里是手写常量，改 spec 必须同时改 `dispatch/dispatcher.cpp`（详见该文件「启动档 × 请求档 = 实得档」一节的警告） |
| [specs/protocol.toml](../specs/protocol.toml) | 线协议：帧、方法、错误码、事件 | `tools/gen-protocol.py --check` |
| [specs/tools/](../specs/tools/) | 每个工具的 JSON Schema | `tools/gen-schema.py --check` |

## 怎么读最省时间

- **只想拍板要不要这么干** → 02 + 03
- **要开始写代码** → AGENTS.md + 10 + 04，然后 06 或 05
- **要评估风险** → 07 + 01
- **觉得慢** → 08，先看预算表和测量方法
- **看不懂英文术语** → 12，按类别查中文名
- **要让 agent 知道编辑器里发生了什么** → 17
