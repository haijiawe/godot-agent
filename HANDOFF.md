# v2 交接：现在到哪、下一步做什么

> 这份文件不是设计散文，是给下一个会话的**防忘清单**。
> 长期方案在 [docs/00-plan.md](docs/00-plan.md)；契约在 [docs/01-g0-contracts.md](docs/01-g0-contracts.md)；
> 真实验收数据在 [docs/04-g0-acceptance.md](docs/04-g0-acceptance.md)。

## 1. 当前状态

| 项 | 状态 |
|---|---|
| v1 | **冻结**，tag `v1-final`；`main` 只保留 v1 参考，不再加 114 工具面的新功能 |
| v2 | 分支 `v2`；G0 已实现并真机验收通过；文档见 `docs/00`–`04` |
| G0 实现 | `engine/modules/agent/` C++ 模块、原生 `AgentDock`、5 个工具、runtime 进程管理、编辑器插件探针、Python 验收驱动 |
| G0 验收 | 连续 3 轮 10/10；无头截图 `unsupported`；120 帧空闲 p50=0 µs、max=1 µs |
| 当前二进制 | `D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe`，v2-only |
| GitHub | `origin` 已配置；以 `git log origin/v2` 为准确认 G0 是否已推送 |

## 2. 已定决策（不要反复推翻）

1. **核心用 C++**，编译进 Godot 4.8 编辑器；不转 GDExtension，不嵌 WebView。
2. **Rust 只做可选控制面**：MCP / 多模型 / 外部 agent；不进入引擎热路径。
3. **Python 只做工程工具**：生成器、检查器、打包、真机测试驱动。
4. **GDScript 只做用户项目脚本**：工具分发、场景操作、UI 不允许用 GDScript 写热路径。
5. **内部调用不走 JSON**：`ToolCall` / `ToolResult` 直接传 `Variant`；JSON-RPC 只做外部适配。
6. **工具面目标 24 个高层工具**，不照搬 v1 的 114 个低层工具。
7. **场景/资源改动必须 `UndoRedo`**；不可撤销操作必须确认门 + `dry_run`。
8. **不覆盖用户文件**：代码修改必须 `mtime + sha256` 冲突检测，危险修改前打 Git 检查点。
9. **不做运行中 C++ 热替换**：改 `agent` 模块自身源码必须外部编译、关旧编辑器、起新二进制。
10. **“操控一切” = 六个控制面 + 游戏命令桥**：场景 / 资源 / 编辑器 / 运行时 / 工作区 / 游戏注册命令；
    不做任意 shell、任意进程、任意内存写、凭据读取、反作弊绕过。

## 3. G0 已完成范围

目标：空项目里完成“生成 Player 场景 → 查询 → 运行 → 截图 → 收尸”，不接真模型，先手工触发。

- [x] `engine/modules/agent/` C++ 模块骨架（`config.py`、`SCsub`、`register_types`）。
- [x] 原生 `AgentDock`：模式、工程路径、可见工具、命令输入、最近调用、run 状态。
- [x] 5 个工具：
  - [x] `workspace.read`：4 MiB 上限，UTF-8 / BOM，sha256，分页；
  - [x] `workspace.apply_patch`：unified diff、`dry_run`、`base_hashes`、整批回滚、备份；
  - [x] `workspace.diagnostics`：`GDScriptParser`，不执行脚本；
  - [x] `scene.query`：`scene_path` 只读载荷 + 当前编辑场景；单场景缓存；
  - [x] `runtime.run`：`start/query`、随机端口 + token、ready marker、截图、停止/强杀。
- [x] 真实任务：创建 `Player` 场景 + 移动脚本 → 运行 → 截图。
- [x] dispatch、RTT、帧、patch、scene 原始数据写入 [docs/04-g0-acceptance.md](docs/04-g0-acceptance.md)。

### 3.1 验收入口

```powershell
cd E:\GitHub\我的项目\godot-agent-v2-wt
D:\Dev\Python315\python.exe tests\g0_smoke.py --runs 3
```

### 3.2 构建

```powershell
cd D:\godot-master\godot-master
$env:PYTHONPATH="$env:TEMP\scons_pkg"
D:\Dev\Python315\python.exe -c "import sys; from SCons.Script import main; sys.exit(main())" `
  platform=windows target=editor accesskit=no d3d12=no `
  module_agenthost_enabled=no module_agent_enabled=yes -j6
```

必须显式关闭 v1 的 `agenthost`：v1 与 v2 都注册 `AgentHost`，同时编译会触发
`Class 'AgentHost' already exists` / `Can't register singleton 'AgentHost'`。

## 4. 下一步：G1

G0 通过后，G1 只做**协议与权限地基**，不扩工具面、不接模型：

- [ ] 能力位继承/拒绝矩阵的单测与假服务端；
- [ ] 统一错误码与 `fix` 自修正字段的契约测试；
- [ ] 取消语义（工具执行中取消、runtime 查询取消）；
- [ ] 确认门：写档/危险档的可见性、拒绝路径、不可撤销操作；
- [ ] 外部 JSON-RPC 适配层只做适配，不改变内部 `Variant` ABI；
- [ ] 把 G0 未覆盖的 patch 边界补成回归：update/delete、`base_hashes`、多文件部分失败回滚。

G1 通过前不要做完整 Workbench、不要做场景批量 mutate、不要接 MCP。

## 5. 容易忘的坑

| 坑 | 处理 |
|---|---|
| 把 v1 的 114 个工具照搬进 v2 | 禁止；v2 目标 24 个高层工具 |
| 同时编译 v1 `agenthost` 与 v2 `agent` | 重复注册 `AgentHost`；必须 `module_agenthost_enabled=no module_agent_enabled=yes` |
| 在编辑器里直接 `scons` 重编译自身 | 不做；Windows 锁 `.exe`，外部构建 + 重启 |
| 用 `fs.write` 直接覆盖代码 | 禁止；走 `workspace.apply_patch`，带 hash/mtime 冲突检测 |
| 写场景不走 `UndoRedo` | 拒绝合并 |
| 把 GDScript 当工具热路径 | 拒绝；只在用户脚本执行工具里出现 |
| 用 `--script` + 自定义 `SceneTree` 验“当前场景” | 不成立；`EditorInterface.open_scene_from_path` 不生效，必须用真实编辑器插件 |
| 编辑器启动扫描期跑 1000 节点基准 | 会得到 40–57 ms 假尖峰；插件必须先等 `EditorFileSystem.is_scanning()` 结束 |
| 每 30 帧无条件刷新 Dock | 会制造 100 µs 级空闲帧尖峰；只在调用数变化时刷新 |
| 把 patch p99 当 G0 门槛 | G0 只约束 p50 ≤30 ms；p99 记录用于后续退化对比 |
| 只看工具数量，不看任务成功率 | v2 验收看 10 个真实任务 ≥9 成功，不看工具数 |
| 把 v1 的 4 条已知 WARN 当 PASS | 那是 v1 基线；v2 每个 WARN 必须重新解释 |

## 6. 关键路径

- v2 工作树：`E:\GitHub\我的项目\godot-agent-v2-wt`，分支 `v2`
- v1 冻结仓库：`E:\GitHub\我的项目\godot-agent-main`，tag `v1-final`
- 构建树：`D:\godot-master\godot-master`；模块 junction：
  `modules\agent` → `E:\GitHub\我的项目\godot-agent-v2-wt\engine\modules\agent`
- 引擎二进制：`bin\godot.windows.editor.x86_64.exe` 与 `.console.exe`
- G0 fixture：`tests/fixtures/g0-project`
- G0 驱动：`tests/g0_smoke.py`
- GitHub：`https://github.com/haijiawe/godot-agent`

## 7. 下一步的唯一动作

按 G1 清单先补**能力位/确认门/错误码/取消**的契约测试与假服务端，再动 G1 代码。
G0 的实现细节只改 bug，不扩功能；任何新工具都要先改契约再实现。
