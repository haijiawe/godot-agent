# AGENTS.md — v2 工作入口

> v2 从零开始；`main` 是 v1 冻结参考，不在这里继续加 114 工具。

## 硬规则

1. 核心用 C++，直接调用 Godot 4.8 编辑器 API；不引入 GDExtension 桥。
2. 内部工具调用不走 JSON；`ToolCall` / `ToolResult` 直接传 `Variant`。
3. 场景/资源改动必须走 `UndoRedo`，裸 `set()` 视为缺陷。
4. 写工具必须声明能力位，默认只读；不可撤销操作必须确认门 + `dry_run`。
5. 不在引擎里执行任意 shell；构建/测试留在 `tools/`。
6. GDScript 只用于用户项目脚本和测试，不写工具热路径。
7. Rust 只做可选控制面（MCP/多模型），不进入引擎热路径。
8. 改协议/工具面必须同步 specs、生成物和 golden test。
9. 交付前跑目录规则、单测、假服务端、真机回归和性能基准。
10. 不覆盖用户文件：代码修改必须 `mtime + sha256` 冲突检测，危险修改前打 Git 检查点。

## 先读

1. [HANDOFF.md](HANDOFF.md) — 当前状态、已定决策、G0 防忘清单
2. [docs/01-g0-contracts.md](docs/01-g0-contracts.md) — G0 的 Tool ABI 与 5 个工具契约
3. [docs/00-plan.md](docs/00-plan.md) — v2 目标、工具面、阶段与验收
4. [docs/INDEX.md](docs/INDEX.md) — 文档地图
