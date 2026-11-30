<!--
dir
purpose: 项目根：人和 agent 的入口（README / AGENTS / HANDOFF）与元配置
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
# 1. 挂引擎（首次）。本机已经把 D:\Godot 挂成 engine\godot（Junction），
#    模块目录 engine\modules\agenthost 又被挂进构建树的 modules\agenthost：
#    改本仓库的代码，构建树立刻可见，不需要拷贝。
mklink /J engine\godot D:\Godot

# 2. 装构建依赖
python -m pip install "scons==4.8.1"

# 3. 编译（首次全量 20~40 分钟；i5-14600KF/20 线程，首次 -j12 防打爆内存）
#    accesskit / d3d12 必须关：本机缺这两个依赖，开着会直接 BUILD_FAIL。
#    不要加 dev_build=yes：产物会改名成 *.dev.x86_64.exe，和所有脚本里的路径不一致。
cd engine\godot
python -m SCons platform=windows target=editor accesskit=no d3d12=no -j12

# 4. 产物
#    engine\godot\bin\godot.windows.editor.x86_64.exe

# 5. 起引擎（三档权限，见 docs/07）：
#    不传 = 只读 33 个工具；--agent-write = 90 个；--agent-allow-danger = 102 个；
#    --agent-allow-all = 104 个（编辑器里；runtime 控制/注入/步进 4 个只在游戏进程）
cd engine\godot\bin
.\godot.windows.editor.x86_64.exe --path <你的项目> --agent-port 4141 --agent-write

# 6. 验收（不需要装任何第三方库）
cd <本仓库>\tests\integration
python run_engine.py --tests all --agent-write
```

**想看"agent 到底能干什么"就跑示例工程**：[examples/demo-project](examples/demo-project/README.md)
里有三条新手任务，回包是照抄真机实测的。

**要做真人盲测/验收**：[examples/blind-test-kit](examples/blind-test-kit/README.md)
是独立可执行包（小工程 + 最小 RPC 客户端 + 自动核验 + 评分表），参与者和主持人材料已分开。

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

**核心里程碑已落地并在真机上验证过**；规格外扩展与已知缺口在表尾单独列出。

| 项 | 状态 | 证据 |
|---|---|---|
| 引擎内模块（C++） | ✅ | 108 个工具 / 296 个参数，编译进引擎；构建 30 秒（增量） |
| 工具面 | ✅ | 规格里的每一个都真机可见可用；只读档 **33** / 写档 **90** / 危险档 **102**（full 档 104，游戏进程只读 25 / 写档 49） |
| 端到端集成测试 | ✅ | M1 331 / M3 143 / UI 122 / T3 138 / P1 96 / M4 79 / game 79 / runtime 64 / batch 81 / logs 39 / script 106 / P5 326 / lifecycle 20 / onboarding 18，全 0 失败（4 条环境性 WARN） |
| 纯 Python 单测 / 基准 | ✅ | `tests/unit` 23/0（秒级）；`b1_idle` 空闲 p50 1 / p95 3 / max 55 µs；`b4_undo_cycle` 真 undo→redo 3 轮、每事务 6–8 ms |
| 上手与插件原型 | ✅ | `onboarding-check.py` 18 PASS / 1 WARN / 约 8 s；`examples/plugin-prototype` 真机 `PLUGIN_PROBE_PASS` |
| 真模型验收 | ✅ | `llm_e2e.py` 9/9；`llm_bigscene.py`（400 兄弟 + 12 层）3/3 |
| 引擎内 LLM 循环 | ✅ | `agent.llm.*` + 停靠面板，真机跑通"建 Crate 三步" |
| 引擎内视觉 | ✅ | 截图 `base64` → `image_url` 内容块（模型只看一轮）；P3 加 4 固定视角 + `save_to` + `vision_mode` 路由；`llm_vision.py` 14/14，auto `images_sent=1`、never `images_sent=0` |
| 脚本工具链 | ✅ | `script.create` / `script.patch` / `script.test_run` / `script.check`；真机 `--tests script` 106/106 |
| 控制面（Rust） | ✅ | `cargo test --workspace --offline` 全绿 |
| 协议 / 工具契约生成物 | ✅ | `gen-protocol.py --check`、`gen-schema.py --check` 双侧最新 |
| 目录规则校验 | ✅ | `check-layout.py` **53 条登记 / 53 目录** / error 0（4 个文件超 1500 行是已知 WARN） |
| 交付门面 | ✅ | [examples/demo-project](examples/demo-project/README.md) + `tools/pre-commit.py` + CI |
| 分发包 | ✅ | `tools/package.py` 产出 `dist/`，`--check` 八项全绿 |
| 二进制旁路 `__bin__` | ✅ | `tools.call` 的 `blob=true` 走 `__bin__` + 二进制帧；M4/T3 真机验过，默认仍 base64 |
| 危险/反射工具族 后半 | ✅ | 7 个规格外工具已实现（`fs.delete` / `engine.settings.set` / `editor.run.scene` / `engine.quit` / `engine.script.eval` / `engine.classdb.call|set`）；P1 真机 96/0 |
| 视觉增强 | ✅ | 4 固定视角（截完恢复相机）、`save_to`、`vision_mode` + 每步图片预算；`llm_vision.py` 14/14 |
| 运行时步进 | ✅ | `runtime.*` 八个工具（含 `runtime.step` 帧门控异步步进）；`--tests runtime` 64/0 |
| 域宽度 | ✅ | script 四件 + animation 6 / tilemap+gridmap 6 / audio 7 / material 3（P5 深度，198/0） |
| MCP 扩展 | ✅ | stdio + SSE、事件转发、`resources/list|read` 均已实现（P6） |

**接手会话请先读 [HANDOFF.md](HANDOFF.md)**：现状、下一步、环境路径、会重复踩的坑都在那里。

## 这个文件的角色

根目录有三个必读文件：

- **`README.md`（本文件）** — 给人看：这是什么、为什么这么设计、从哪开始
- **[AGENTS.md](AGENTS.md)** — 给 agent 看：必须遵守的规则、任务 → 路径映射、验证命令
- **[HANDOFF.md](HANDOFF.md)** — 给接手的人/agent 看：现在真实是什么样、从哪继续

其余一切都在子目录里，每个子目录的 `README.md` 顶部都有一段机器可读的
`<!-- dir ... -->` 头部块，声明它的目的、层、依赖和禁区。
`tools/check-layout.py` 会校验这些声明与 [specs/layout.toml](specs/layout.toml) 一致。
