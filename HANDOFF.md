# v2 交接：现在到哪、下一步做什么

> 这份文件不是设计散文，是给下一个会话的**防忘清单**。
> 长期方案在 [docs/00-plan.md](docs/00-plan.md)；本文件只写“现在真实状态”和“下一步别做错”。

## 1. 当前状态

| 项 | 状态 |
|---|---|
| v1 | **冻结**，tag `v1-final`；`main` 只保留 v1 参考与文档，不再加 114 工具面的新功能 |
| v2 | GitHub 分支 `v2` 已建立，根提交 `6841e20`；分支内已有 README / AGENTS / HANDOFF / `.gitignore` / `docs/00-plan.md` / `docs/01-g0-contracts.md` / `docs/02-functional-spec.md` / `docs/03-quality-gates.md` / `docs/INDEX.md` |
| v2 实现 | **尚未开始**；没有 C++ 模块、没有工具、没有 UI |
| GitHub | `origin` 已配置；`main` 与 `v2` 均已推送（以 `git log origin/main`、`git log origin/v2` 为准） |
| 本地备份 | `v1-final` 标签 + `dist/backup-*.bundle` 保留 |

## 2. 已定决策（不要反复推翻）

1. **核心用 C++**，编译进 Godot 4.8 编辑器；不转 GDExtension，不嵌 WebView。
2. **Rust 只做可选控制面**：MCP / 多模型 / 外部 agent；不进入引擎热路径，不重复实现工具循环。
3. **Python 只做工程工具**：生成器、检查器、打包、真机测试驱动。
4. **GDScript 只做用户项目脚本**：工具分发、场景操作、UI 不允许用 GDScript 写热路径。
5. **内部调用不走 JSON**：`ToolCall` / `ToolResult` 直接传 `Variant`；JSON-RPC 只做外部适配。
6. **工具面目标 24 个高层工具**，不照搬 v1 的 114 个低层工具。
7. **场景/资源改动必须 `UndoRedo`**；不可撤销操作必须确认门 + `dry_run`。
8. **不覆盖用户文件**：代码修改必须 `mtime + sha256` 冲突检测，危险修改前打 Git 检查点。
9. **不做运行中 C++ 热替换**：改 `agent` 模块自身源码必须外部编译、关旧编辑器、起新二进制。
10. **“操控一切” = 六个控制面 + 游戏命令桥**：场景 / 资源 / 编辑器 / 运行时 / 工作区 / 游戏注册命令；
    不做任意 shell、任意进程、任意内存写、凭据读取、反作弊绕过。

## 3. G0 下一阶段（最小纵向切片）

目标：空项目里完成“生成 → 改代码 → 运行 → 截图”的闭环，不接真模型也可以先手工触发。
精确参数、返回和验收见 [docs/01-g0-contracts.md](docs/01-g0-contracts.md)；长期职责和接口见
[docs/02-functional-spec.md](docs/02-functional-spec.md)。

- [ ] 在 `v2` 分支建立 `engine/modules/agent/` C++ 模块骨架（`config.py`、`SCsub`、`register_types`）。
- [ ] 原生 `AgentDock`：端点状态、prompt 输入、最近调用；只读快照，不阻塞主线程。
- [ ] 5 个工具：
  - [ ] `workspace.read`（只读）
  - [ ] `workspace.apply_patch`（统一 Diff，冲突检测，`dry_run`，整批原子）
  - [ ] `workspace.diagnostics`（GDScript parse/analyze）
  - [ ] `scene.query`（逻辑路径/属性；支持 `scene_path` 只读载荷）
  - [ ] `runtime.run`（启动/查询/截图/停止一个 `run_id`，G0 只做 smoke）
- [ ] 一个真实任务：创建 `Player` 场景 + 移动脚本 → 运行 → 截图。
- [ ] 记录 dispatch、RTT、UI 帧、patch 耗时，写入 `docs/08` 或 v2 性能文档。

G0 通过前不要扩工具面、不要做完整 Workbench、不要接 MCP。

## 4. 容易忘的坑

| 坑 | 处理 |
|---|---|
| 把 v1 的 114 个工具照搬进 v2 | 禁止；v2 目标 24 个高层工具 |
| 为了“性能”把 Rust 并进 C++ | 不做；LLM 往返 300–3000 ms，合并进程收益远小于分层代价 |
| 在编辑器里直接 `scons` 重编译自身 | 不做；Windows 锁 `.exe`，外部构建 + 重启 |
| 用 `fs.write` 直接覆盖代码 | 禁止；走 `workspace.apply_patch`，带 hash/mtime 冲突检测 |
| 写场景不走 `UndoRedo` | 拒绝合并 |
| 把 GDScript 当工具热路径 | 拒绝；只在用户脚本执行工具里出现 |
| 只看工具数量，不看任务成功率 | v2 验收看 10 个真实任务 ≥9 成功，不看工具数 |
| 把 v1 的 4 条已知 WARN 当 PASS | 那是 v1 基线；v2 每个 WARN 必须重新解释，不能继承“通过” |

## 5. 关键路径

- v1 仓库：`E:\GitHub\我的项目\godot-agent-main`
- v1 构建树：`D:\godot-master\godot-master`（Godot 4.8，模块通过 junction 挂入）
- v2 分支：`v2`（当前是计划 + 契约 + 功能规格，代码从 G0 开始）
- GitHub：`https://github.com/haijiawe/godot-agent`
- v1 自开发闸门（参考，不在 v2 直接可用）：`python tools/self-dev.py check`
- v1 真机回归（仅作行为参考）：`python tests/integration/run_engine.py --exe <console.exe> --tests p5`

## 6. 下一步的唯一动作

在 `v2` 分支建立 **G0 的 C++ 模块骨架 + 原生 Dock + 5 个工具**，先用一个真实任务打通链路。
在这之前，不改 `main`，不扩工具面，不接模型。
