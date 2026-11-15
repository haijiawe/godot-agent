<!--
dir
purpose: 项目根：人和 agent 的唯一入口，只放两个入口文件和元配置
owner: root
layer: 0
depends: []
forbidden: []
-->
# GodotAgent

把 **agent 的工具能力** 做进游戏引擎，性能优先。

基于 Godot 4.8-dev（上游 `godotengine/godot`，HEAD `4d0d43b77dd2ffbd7dc867c08bcc3dd9962fd7e7`），
**继承引擎内核，重写我们自己的那一层**。

---

## 这是什么

一个 **workspace 仓库**，不是引擎的分叉副本。它把三样东西分开管理：

| 层 | 位置 | 谁维护 | 改动策略 |
|---|---|---|---|
| 引擎内核 | `engine/godot/`（挂载上游源码，钉到具体 commit） | 上游 Godot | **只读**，通过 patch 系列微调 |
| 引擎内模块 | `engine/modules/agenthost/` | 我们 | C++ 原生模块，编译进引擎 |
| 控制面 | `control-plane/`（Rust） | 我们 | 独立进程，可单独替换 |

带来的效果：

- 上游更新 = 换 commit + 重放 patch，冲突面收窄到一个模块 + 一个小 patch 集
- 引擎内零 ABI 开销（不是 GDExtension，是编译进引擎的模块）
- 控制面崩溃不影响编辑器；控制面可以用任意语言重写，协议不变

## 为什么不"从零重写引擎"

引擎本体 **1,306,529 行 / 3,570 个文件**，第三方 **1,444,707 行**；
`servers/rendering/shader_language.cpp` 单文件 10,859 行，`rendering_device.cpp` 8,607 行，
`editor/editor_node.cpp` 8,401 行；渲染后端覆盖 Vulkan / D3D12 / Metal / OpenGL，
平台层覆盖 Windows / Linux / macOS / Android / iOS / Web。

从零重写到功能对等是 **5–10 人年** 的工程量，而你要的是"agent 的工具能力"——
这部分只占引擎的 **1% 不到**。所以：**继承 99%，重写 1%，但把这 1% 的边界和规范定死。**

详见 [docs/02-strategy.md](docs/02-strategy.md) 与 [adr/0001](adr/0001-fork-not-rewrite.md)。

## 五分钟上手

```powershell
# 1. 挂引擎（首次；也可直接把 D:\Godot 挂成 engine\godot）
mklink /J engine\godot D:\Godot

# 2. 装构建依赖
python -m pip install "scons==4.8.1"

# 3. 编译（首次全量 20~40 分钟；i5-14600KF/20 线程，首次 -j12 防打爆内存）
cd engine\godot
python -m SCons platform=windows target=editor dev_build=yes -j12

# 4. 产物
#    engine\godot\bin\godot.windows.editor.x86_64.exe

# 5. 起引擎 + 起控制面
cd engine\godot\bin
.\godot.windows.editor.x86_64.exe --path <你的项目> -- --agent-port=4141
cd ..\..\..\control-plane
cargo run --release -- --engine ws://127.0.0.1:4141 --mcp stdio
```

## 文档地图

| 想知道 | 去读 |
|---|---|
| 这个引擎底子如何（硬数据） | [docs/01-engine-assessment.md](docs/01-engine-assessment.md) |
| 为什么这样换、有哪几条路 | [docs/02-strategy.md](docs/02-strategy.md) |
| 用什么语言/工具链，为什么 | [docs/03-tech-stack.md](docs/03-tech-stack.md) |
| 整体长什么样、数据怎么流 | [docs/04-architecture.md](docs/04-architecture.md) |
| 线协议长什么样 | [docs/05-protocol.md](docs/05-protocol.md) |
| agent 到底能调什么 | [docs/06-tool-surface.md](docs/06-tool-surface.md) |
| 怎么保证不把项目改坏 | [docs/07-safety-undo.md](docs/07-safety-undo.md) |
| 性能预算与怎么量 | [docs/08-performance.md](docs/08-performance.md) |
| 怎么编译、怎么验收 | [docs/09-build-and-verify.md](docs/09-build-and-verify.md) |
| **目录规则（人 + agent 都能懂）** | [docs/10-directory-rules.md](docs/10-directory-rules.md) |
| 分几步走、每步验收标准 | [docs/11-roadmap.md](docs/11-roadmap.md) |
| **英文术语的中文名** | [docs/12-glossary.md](docs/12-glossary.md) |
| 为什么做了这个决定 | [adr/](adr/README.md) |
| 机器可读的规则 | [specs/](specs/README.md) |

**给 agent 的入口是 [AGENTS.md](AGENTS.md)，不是这个文件。**

## 当前状态

| 项 | 状态 | 证据 |
|---|---|---|
| 引擎源码就位并侦察完毕 | ✅ | [docs/01](docs/01-engine-assessment.md) 全部为真实统计 |
| 架构/协议/工具面/安全/性能/目录/路线图文档 | ✅ | `docs/00`–`docs/12` |
| 模块骨架已落盘（**未编译验证**） | ⬜ | `engine/modules/agenthost/README.md` + `tests/README.md`（暂无代码） |
| 目录规则校验器可运行 | ✅ | `python tools/check-layout.py` |
| 引擎已编译验证 | ⬜ | 未装 SCons，见 [docs/09](docs/09-build-and-verify.md) M0 |
| 控制面 Rust 代码 | ⬜ | M5 |

## 这个文件的角色

根目录只有两个必读文件：

- **`README.md`（本文件）** — 给人看：这是什么、为什么这么设计、从哪开始
- **[AGENTS.md](AGENTS.md)** — 给 agent 看：必须遵守的规则、任务 → 路径映射、验证命令

其余一切都在子目录里，每个子目录的 `README.md` 顶部都有一段机器可读的
`<!-- dir ... -->` 头部块，声明它的目的、层、依赖和禁区。
`tools/check-layout.py` 会校验这些声明与 [specs/layout.toml](specs/layout.toml) 一致。