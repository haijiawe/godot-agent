<!--
dir
purpose: 人读文档：愿景、评估、策略、架构、协议、安全、性能、路线图
owner: root
layer: 0
depends: []
forbidden: [engine, control-plane]
-->
# docs/ — 给人读的说明

这里的每一篇都回答一个问题。**按序号读，不要跳**（后面的假设前面的结论）。

| # | 文件 | 回答的问题 |
|---|---|---|
| — | [INDEX.md](INDEX.md) | 全部文档的入口与阅读路径 |
| — | [../HANDOFF.md](../HANDOFF.md) | 接手会话：现在真实是什么样、从哪继续 |
| 00 | [00-vision.md](00-vision.md) | 要做成什么样、怎么算成功、明确不做什么 |
| 01 | [01-engine-assessment.md](01-engine-assessment.md) | 这个引擎的底子如何（全部是真实统计） |
| 02 | [02-strategy.md](02-strategy.md) | 有四条路，为什么选这条 |
| 03 | [03-tech-stack.md](03-tech-stack.md) | 用什么语言、什么工具链、为什么 |
| 04 | [04-architecture.md](04-architecture.md) | 分层、线程、请求生命周期、句柄 |
| 05 | [05-protocol.md](05-protocol.md) | 线上字节长什么样 |
| 06 | [06-tool-surface.md](06-tool-surface.md) | agent 能调什么、怎么命名 |
| 07 | [07-safety-undo.md](07-safety-undo.md) | 怎么保证不把项目改坏 |
| 08 | [08-performance.md](08-performance.md) | 预算多少、怎么量、退化了怎么发现 |
| 09 | [09-build-and-verify.md](09-build-and-verify.md) | 怎么在这台机器上编译、怎么验收 |
| 10 | [10-directory-rules.md](10-directory-rules.md) | 目录为什么这么分、人和 agent 怎么读 |
| 11 | [11-roadmap.md](11-roadmap.md) | 分几步走、每步的出口标准 |
| 12 | [12-glossary.md](12-glossary.md) | 英文术语和中文名怎么对应 |
| 13 | [13-ui-chinese.md](13-ui-chinese.md) | 编辑器界面怎么中文化 |
| 14 | [14-ux-operations.md](14-ux-operations.md) | 命令层 / 状态层 / 输入注入层怎么取舍 |
| 15 | [15-release.md](15-release.md) | 怎么打包、怎么跟上上游 |
| 16 | [16-gotchas.md](16-gotchas.md) | 踩过哪些坑 |
| 17 | [17-events.md](17-events.md) | 世界变了 agent 怎么知道、哪些变化它收不到 |
| 18 | [18-competitive-analysis.md](18-competitive-analysis.md) | 别人做到哪一步、我们强在哪、弱在哪 |
| 19 | [19-plugin-prototype.md](19-plugin-prototype.md) | 薄插件能做什么、替代不了 fork 的四件事 |
| 20 | [20-onboarding.md](20-onboarding.md) | 从零起引擎跑通三条任务的完整路径 |
| 21 | [21-native-workbench.md](21-native-workbench.md) | 原生 Agent 工作台的目标架构与 P15–P20 分期 |
| 22 | [22-greenfield-v2.md](22-greenfield-v2.md) | v2 从零重构：C++ 核心、约 20 个高层工具、G0–G7 |
| — | [../V2-HANDOFF.md](../V2-HANDOFF.md) | v2 当前状态、已定决策与 G0 防忘清单 |

## 写作规则

- **一篇只回答一个问题。** 目录规则不写进架构文档。
- **数字必须有来源。** "1,306,529 行"来自实际统计，不是估的。
- **说结论，再说理由，再说代价。** 只讲好处的地方通常是没想清楚。
- **不写路线图的重复内容。** 计划去 11，理由去 [../adr/](../adr/README.md)。

## 这个目录可以出现绝对路径

`docs/09` 要给人能直接粘的命令，`docs/10` 在讲路径本身。
`specs/layout.toml` 的 `absolute_path_check_dirs` 已经把这些文件排除在检查之外。

## 与代码的关系

文档不是代码的镜像。**代码是事实，文档是理由。**
两者冲突时：改代码前先确认文档里的理由是否还成立；如果理由变了，
先改文档和 ADR，再改代码——这样下一个人（或 agent）不会把旧理由当约束。