# v2 交接（v1 侧索引）

> v1 功能已冻结在 tag `v1-final`；v2 从零重构在 GitHub 分支 `v2` 上进行。
> **v2 的权威交接、计划和契约都在 `v2` 分支**，本文只保留 v1 侧入口，避免两份状态漂移。

## 1. 去哪里看

| 内容 | 位置 |
|---|---|
| v2 当前状态 / 下一步 | [`v2/HANDOFF.md`](https://github.com/haijiawe/godot-agent/blob/v2/HANDOFF.md) |
| v2 阶段计划 | [`v2/docs/00-plan.md`](https://github.com/haijiawe/godot-agent/blob/v2/docs/00-plan.md) |
| G0 五个工具契约 | [`v2/docs/01-g0-contracts.md`](https://github.com/haijiawe/godot-agent/blob/v2/docs/01-g0-contracts.md) |
| 按职能域拆的功能规格 | [`v2/docs/02-functional-spec.md`](https://github.com/haijiawe/godot-agent/blob/v2/docs/02-functional-spec.md) |
| 质量闸门 / 测试矩阵 / RACI | [`v2/docs/03-quality-gates.md`](https://github.com/haijiawe/godot-agent/blob/v2/docs/03-quality-gates.md) |
| v1 接手说明 | [HANDOFF.md](HANDOFF.md) |
| v1 项目说明书 | [README.md](README.md) |

## 2. 已定方向（一句话版）

- **核心 C++17 引擎模块**：原生 UI、工具执行、场景/资源、Runtime、本地 LLM 循环；
- **Rust 只做可选控制面**：MCP / 多模型 / 外部 agent，不进入热路径；
- **Python 只做工程工具**：生成、检查、打包、真机测试；
- **GDScript 只做用户项目脚本**：不写工具热路径；
- **内部 ABI 不经过 JSON**：`ToolCall` / `ToolResult` 直接传 `Variant`；
- **v2 目标是 24 个高层工具**，G0 先做 5 个；不照搬 v1 的 114 个低层工具；
- **“操控一切” = 六个控制面 + 游戏命令桥**：场景 / 资源 / 编辑器 / 运行时 / 工作区 / 游戏注册命令；
  不做任意 shell、任意进程、任意内存写、凭据读取、反作弊绕过；
- **不做运行中 C++ 热替换**：改模块自身必须外部编译、重启编辑器。

## 3. 当前真实状态

| 项 | 状态 |
|---|---|
| v1 | 冻结，tag `v1-final`；`main` 只做文档/安全修复 |
| v2 | orphan 分支 `v2` 已建立；只有文档与契约，**代码未开始** |
| G0 | 契约已定；下一步建立 `engine/modules/agent/` 骨架 + 原生 Dock + 5 个工具 |
| GitHub | `main` / `v2` 均已推送 |

## 4. G0 的下一步

1. 建立 `engine/modules/agent/`（`config.py`、`SCsub`、`register_types`）；
2. 原生 `AgentDock`（状态 + 输入 + 最近调用，只读快照）；
3. 5 个工具：`workspace.read`、`workspace.apply_patch`、`workspace.diagnostics`、
   `scene.query`（支持 `scene_path`）、`runtime.run`（G0 只做 smoke）；
4. 空项目任务：写 `player.tscn` + `player.gd` → 诊断 → 运行 → 截图；
5. 记录 dispatch / RTT / UI 帧 / patch 耗时。

G0 通过前不扩工具面、不做完整 Workbench、不接 MCP。
