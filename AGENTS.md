# AGENTS.md — v2 工作入口

> v2 从零开始；`main` 是 v1 冻结参考，不在这里继续加 114 工具。

## 当前阶段

**G0 最终二进制连续 3 轮 10/10（1 MB patch p50 16.044 / 19.583 / 19.597 ms；1000 节点热查询 p50 3.330 / 4.603 / 3.567 ms；日志 `%TEMP%\g0-final-10.out`）；G1 内核已实现并验收（L1 5 组/108 断言 + L2 32 + L3 83）；G2 已实现 patch 边界、`workspace.search`、`workspace.diagnostics`、CodeService `workspace.symbols` 与 Git `checkpoint/restore`，共 103 项真机连续 3 次通过（含 W6 回滚、W9 与符号缓存）；C6 游戏进程三档 × 20 断言连续 3 次通过；G3a 场景批量修改/Undo/Redo、`scene.open/save`、节点句柄（含 4096 上限）、按 `UndoRedo` 历史隔离的 `scene_version/base_version`、信号连接与参数签名校验、节点组与场景实例化 187 项通过；批量 delete 动态确认门已覆盖；G3b 资源句柄/属性/保存/挂载与异步导入（含 8 路径批量导入确认门）102 项通过；独立 `stale_handle` 已覆盖节点与资源；工具契约已收口到 `specs/` 生成器**：v2 分支已有
`engine/modules/agent/`、可运行构建、18 个产品工具与 G1 会话/能力位/确认门内核。
G1 证据见 `docs/05-g1-acceptance.md`；G2 切片证据见 `docs/06-g2-patch-acceptance.md`。
L1 已覆盖参数收敛、能力位/可见性、token 参数摘要、tier 截断、patch 文本与解析。
G2 工作区切片、C6 游戏进程与 G3a 场景切片已完成；G3b 资源生命周期与异步导入已完成；场景 open/save、节点句柄租约与独立 `stale_handle` 已完成。
不要把文档里的 G3–G7 计划写成“已实现”，也不要引用 v1 的测试结果冒充 v2。

## 硬规则

1. 核心用 C++，直接调用 Godot 4.8 编辑器 API；不引入 GDExtension 桥。
2. 内部工具调用不走 JSON；`ToolCall` / `ToolResult` 直接传 `Variant`。
3. 场景/资源改动必须走 `UndoRedo`，裸 `set()` 视为缺陷。
4. 写工具必须声明能力位，默认只读；不可撤销操作必须确认门 + `dry_run`。
5. 不在引擎里执行任意 shell；构建/测试留在 `tools/`。
6. GDScript 只用于用户项目脚本和测试，不写工具热路径。
7. Rust 只做可选控制面（MCP/多模型），不进入引擎热路径。
8. 改工具面必须改 `specs/tools/*.toml`，再跑 `tools/gen-tool-specs.py` 生成
   `register_tools.cpp`；`register_tools.cpp` 是生成物，不手改。
9. 交付前跑 `python tools/check.py`（契约 + Python 语法），加对应真机回归和性能基准。
10. 不覆盖用户文件：代码修改必须 `mtime + sha256` 冲突检测，危险修改前打 Git 检查点。

## 先读

1. [HANDOFF.md](HANDOFF.md) — 当前状态、已定决策、G0 防忘清单
2. [docs/01-g0-contracts.md](docs/01-g0-contracts.md) — G0 的 Tool ABI 与 5 个工具契约（G0 历史快照；当前 18 个含 search/diagnostics/symbols/Git/scene/resource/import）
3. [docs/02-functional-spec.md](docs/02-functional-spec.md) — 按职能域拆的长期接口与不变量
4. [docs/03-quality-gates.md](docs/03-quality-gates.md) — 测试矩阵、性能口径、阶段门、RACI
5. [docs/00-plan.md](docs/00-plan.md) — v2 目标、工具面、阶段与验收
6. [docs/INDEX.md](docs/INDEX.md) — 文档地图
7. [specs/README.md](specs/README.md) — 工具契约单一来源与生成器

## 无引擎闸门

```text
python tools/check.py          # 工具契约 + Python 语法；每次改工具/脚本后跑
python tests/g1_contract.py    # G1 L2 假服务端 32 条
```

原生单测（Godot `tests=yes` 测试二进制，不建工程、不启动场景）：

```powershell
cd D:\godot-master\godot-master
$env:PYTHONPATH="$env:TEMP\scons_pkg"
D:\Dev\Python315\python.exe -c "import sys; from SCons.Script import main; sys.exit(main())" `
  platform=windows target=editor accesskit=no d3d12=no `
  module_agenthost_enabled=no module_agent_enabled=yes tests=yes -j6
.\bin\godot.windows.editor.x86_64.console.exe --test --test-case="*[Agent]*"
# [doctest] test cases: 5 | 5 passed | 0 failed
```

`tests=yes` 会改写同一个 `bin`；跑完单测后要用不带 `tests=yes` 的命令重建正式二进制。

真机回归（需要 `bin/godot.windows.editor.x86_64.console.exe`）：

```text
python tests/g1_smoke.py       # G1 L3 83 条（当前工具面）
python tests/g2_smoke.py       # G2 patch + search + diagnostics + CodeService + Git 103 条
python tests/c6_game.py        # C6 游戏进程三档 × 20 条（不带 --editor）
```

G2 需要 Git；PATH 里没有时设 `GIT_EXECUTABLE` 指向 `git.exe`（本机
`D:\Dev\Git\cmd\git.exe`）。`g2_smoke.py` 会自己把该变量传给编辑器子进程。
