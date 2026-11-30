# Godot Agent v2

Godot 4.8 编辑器内的原生 Agent 工作台。目标不是继续堆 v1 的 114 个低层工具，而是从零做一条可验证的开发闭环：

```text
理解项目 -> 计划 -> 改代码 -> 诊断 -> 运行 -> 看日志/截图 -> 修复
```

- 核心：C++ 引擎模块（原生 UI、工具执行、场景/资源、LLM 本地循环）
- 可选：Rust 控制面（MCP / 多模型 / 外部 agent）
- 工程工具：Python（生成器、检查、打包、真机测试）
- 用户项目：GDScript / C# / shader，不作为 agent 热路径

当前状态：**G0 最小闭环已实现并真机验收通过**（5 个工具 + 原生 Dock，连续 3 轮 10/10）。完整计划见 [docs/00-plan.md](docs/00-plan.md)，G0 工具契约见 [docs/01-g0-contracts.md](docs/01-g0-contracts.md)，按职能拆分的实现规格见 [docs/02-functional-spec.md](docs/02-functional-spec.md) 和 [docs/03-quality-gates.md](docs/03-quality-gates.md)，验收证据见 [docs/04-g0-acceptance.md](docs/04-g0-acceptance.md)，接手先读 [HANDOFF.md](HANDOFF.md)。
