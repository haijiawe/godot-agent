# 10 · 目录规则（人和 agent 都能看懂）

这份文档解决一个具体问题：

> 人和 agent 读同一个仓库，**必须得到同一个答案**。
> 人靠上下文推测，agent 靠检索定位——推测会错，检索会漏。
> 所以不能让任何一方"猜"。

做法：**一份机器可读的事实来源 + 一套人可读的固定格式 + 一个 CI 强制检查**。
三者缺一不可：只有文档会腐烂，只有检查会没人看。

## 1. 三类读者，三种视图，一个真相

```
                    ┌─────────────────────────┐
                    │  specs/layout.toml      │  ← 唯一事实来源（机器）
                    │  每个目录：目的/层/依赖/禁止│
                    └───────────┬─────────────┘
              ┌─────────────────┼─────────────────┐
              ▼                 ▼                 ▼
      ┌───────────────┐ ┌───────────────┐ ┌───────────────┐
      │ README.md     │ │ AGENTS.md     │ │ check-layout  │
      │ 人：从哪开始读 │ │ agent：任务→路径│ │ CI：强制一致  │
      └───────────────┘ └───────────────┘ └───────────────┘
```

| 视图 | 给谁 | 回答什么问题 | 形式 |
|---|---|---|---|
| `specs/layout.toml` | 机器 | 这个目录允许放什么、谁的、能依赖谁 | TOML |
| `README.md` | 人 | 这是什么、我该先读哪个 | 散文 + 树 |
| `AGENTS.md` | agent | 我要改 X，改哪个文件 | 表格 + 硬规则 |
| `tools/check-layout.py` | CI | 三者是否漂移 | 退出码 |

**漂移检测是关键。** 没有它，三个月后 `layout.toml` 说 A、README 说 B、
实际是 C——agent 会照着过期的规则自信地改错地方。这比没有文档更糟。

## 2. 目录规则：七条硬约束

### 规则 1 · 每个目录都必须有声明的目的

`specs/layout.toml` 里没有的目录 → CI 失败。`purpose` 为空 → CI 失败。

理由：一个没人能一句话说清用途的目录，就是垃圾场。垃圾场是 agent 迷路的第一原因。

### 规则 2 · 目录名说"装什么"，文件名说"是什么"

| 好 | 坏 | 为什么 |
|---|---|---|
| `tools/builtin/scene_node.cpp` | `tools/scene.cpp` | 前缀即分类 |
| `specs/tools/scene.toml` | `specs/scene_tools.toml` | 目录 = 命名空间 |
| `undo/transaction.cpp` | `undo/undo_manager_v2.cpp` | `v2` 说明没想清楚 |

命名规范（`check-layout.py` 强制）：

- 目录与文件：`lowercase-kebab-case`，**不用下划线**（除 C++/Rust 源文件按各自语言惯例）
  - 例外白名单：`snake_case` 允许用于 C++/Rust/Python 源文件与 `res://` 下的引擎约定名
- **禁止**：`temp`、`misc`、`utils`、`common`、`helpers`、`stuff`、`new`、`old`、`v2`、`bak`、
  `test2`、`最终版`
- **禁止**缩写表之外的缩写。缩写表在 `specs/abbreviations.toml`，目前只有：
  `db`(database)、`cfg`(config)、`msg`(message)、`req`(request)、`resp`(response)、
  `rpc`、`ws`(websocket)、`io`、`api`、`ui`、`fs`(filesystem)
- 目录用**单数**（`tool/` 不叫 `tools/`）**只在它装"一个概念的实现"时**；
  装"多个同类成员"时用复数。判断标准：`ls` 出来是不是一组并列的东西。

### 规则 3 · 深度上限 4 层，宽度上限 15

从根算起，任何目录深度 ≤ 4；单目录直接子项 ≤ 15。

理由：
- 人的短期记忆一次抓 7±2 个，超过 15 个就无法"一眼扫完"
- agent 的路径猜测成本随深度指数上升（每层一次可能的错）

超了怎么办：**分组，不要摊平**。`tests/` 下 300 个文件 → `tests/unit/undo/` 等。

### 规则 4 · 依赖方向单向，由层级号强制

每个目录有 `layer` 号。**只能依赖 `layer` 更小的目录，不能反过来，不能同级互依。**

```
layer 0  specs/  docs/  adr/          ← 只被别人读，不依赖任何代码
layer 1  engine/control-plane 的 core/ ← 纯逻辑，无 IO，无 UI
layer 2  协议、句柄、撤销、调度        ← 依赖 1
layer 3  工具实现                      ← 依赖 2
layer 4  编辑器集成、CLI、入口          ← 依赖 3
layer 5  tests/ benchmarks/ tools/     ← 可以依赖任何层
```

`check-layout.py` 扫 `#include`/`use` 语句比对 `depends` 与 `forbidden` 列表。
违反 → CI 失败并打印违规行。

C++ 侧的 `forbidden` 除了模块子目录名，还可以写**引擎头的一级名**（`core` / `scene` /
`servers` / `editor`）：写了就真的扫 `#include` 比对。例如 `dispatch/`、`protocol/`、
`handle/` 的 `forbidden` 里有 `editor`，它们 include 一个 `editor/*.h` 就会失败。
归属目录按**最深**的已登记路径算，所以 `tools/builtin/scene/` 这类子条目的 `forbidden`
也生效——2026-11-29 之前只认第一段，深层条目等于没写。

**为什么用数字而不是"说好的分层"**：因为"说好的分层"六个月后一定烂。
数字能被脚本检查，也能被新人一眼记住。

### 规则 5 · 一个概念只住一个地方

| 概念 | 唯一住所 | 不许出现在 |
|---|---|---|
| 协议编解码 | `engine/modules/agenthost/protocol/` | 工具实现里 |
| 工具的参数校验 | `.../tools/` | 协议层 |
| 目录/路径规则（本文件） | `specs/layout.toml` | 散落在代码注释里 |
| 错误码 | `specs/protocol.toml` | 在 4 个 cpp 里各写一遍 |
| 能力位 | `specs/capabilities.toml` | 硬编码在 if 里 |

**判据测试**：如果同一个常量/表/规则在两个地方出现过，就有第二个真相，
就一定会漂移。CI 检查"错误码字面量只允许出现在生成文件里"。

### 规则 6 · 测试与被测代码同构，不共处

```
engine/modules/agenthost/undo/transaction.cpp
tests/unit/agenthost/undo/transaction_test.cpp     ← 镜像路径
```

**不**把测试放 `undo/transaction_test.cpp` 旁边。理由：
- 引擎的 SCons 会把同目录 `*.cpp` 全编进去，测试进产物 = 体积 + 污染
- 镜像路径让人和 agent 都能"反过来推断"：看到测试路径就知道被测文件在哪

### 规则 7 · 项目根可以随便挪，内部只用相对路径

**这是一条硬规则，直接服务于"我去新的文件夹开始工作"。**

- 仓库内任何配置/脚本/文档**不写绝对路径**
- `layout.toml` 的路径全部相对根
- 构建脚本用 `__file__` 推导根，不用 `D:\...`
- 环境相关的绝对路径只允许出现在 `.env.local`（git 忽略）

所以 `E:\GitHub\我的项目\godot-agent-main` 只是**当前**的根。改名或换盘都不影响任何东西。
本机唯一的外部路径是 `D:\godot-master\godot-master`（上游源码/构建树），
用**反向 junction** 把本仓库的 `engine/modules/agenthost` 挂进去（见 `HANDOFF.md` §1）；
`engine/godot/` 目录不存在，不是缺文件。

## 3. 固定格式：每个目录的 README 头部机器可读块

每个**目录**（不只根）有一个 `README.md`，开头是这样一个块：

```markdown
<!-- dir
purpose: JSON-RPC 2.0 编解码、帧格式、错误码映射
owner: protocol
layer: 2
depends: [core]
forbidden: [tools, editor]
file_types: [.cpp, .h]
max_files: 40
-->
# protocol

一句话：**把字节变成 ToolCall，把 ToolResult 变回字节。**

## 这里有什么
| 文件 | 干什么 |
|---|---|
| `frame.cpp` | 分帧、长度前缀、二进制帧 |
| `codec.cpp` | JSON ↔ ToolCall/ToolResult |
| `errors.cpp` | 错误码表（从 specs/protocol.toml 生成） |

## 这里不放什么
- 不校验参数（那是 `tools/` 的事）
- 不碰编辑器对象（那是 layer 4）

## 改这里前先读
- `docs/05-protocol.md`
- `specs/protocol.toml`
```

**为什么用 HTML 注释**：GitHub/编辑器会把 `<!-- -->` 渲染成不可见，
所以它不影响人读；同时它就是合法文本，脚本正则一抓就有。

字段语义：

| 字段 | 类型 | 含义 |
|---|---|---|
| `purpose` | 一句话 | 必须能回答"我为什么来这里" |
| `owner` | 标识 | 出问题找谁；同时是 CODEOWNERS 来源 |
| `layer` | 0–5 | 见规则 4 |
| `depends` | 目录名列表 | 允许依赖的 |
| `forbidden` | 目录名列表 | 明确禁止的（比 depends 更醒目，防误判） |
| `file_types` | 扩展名列表 | 放错类型文件 → CI 警告 |
| `max_files` | 整数 | 超过 → CI 警告"该拆了" |

**`forbidden` 是这套设计的精髓**：正向白名单（depends）人不会读，
反向黑名单（"这里不许碰 editor"）人会记住，agent 会遵守。

## 4. 目录树（当前设计）

```
<根>/
├── README.md                 人：五分钟上手
├── AGENTS.md                 agent：十条硬规则 + 任务→路径
├── specs/                    ⚙ 机器可读事实来源（layer 0）
│   ├── layout.toml           目录规则（本文件的数据版本）
│   ├── capabilities.toml     能力位
│   ├── protocol.toml         错误码/方法名/事件名（代码从这里生成）
│   ├── abbreviations.toml    唯一允许的缩写表
│   └── tools/
│       ├── scene.toml        工具定义，一个命名空间一个文件
│       ├── resource.toml
│       └── editor_ui.toml    （规格已定，实现未开始）
├── docs/                     📖 人读文档（layer 0）
│   ├── INDEX.md              读的顺序
│   ├── 00-vision.md … 20-onboarding.md
├── adr/                      🧾 决策记录（layer 0）
│   ├── 0001-fork-not-rewrite.md
│   ├── 0002-gdextension-vs-module.md
│   ├── 0003-jsonrpc-over-websocket.md
│   └── 0004-rust-control-plane.md
├── engine/                   ⚙ 引擎侧，全部是我们写的代码
│   ├── godot/                本机不存在：反向 junction 见 HANDOFF §1（不要建）
│   ├── modules/agenthost/    ✅ 我们唯一会编进引擎的目录
│   │   ├── config.py         SCons 发现入口
│   │   ├── SCsub
│   │   ├── register_types.cpp/h
│   │   ├── runtime/          生命周期、Engine 单例、每帧钩子
│   │   ├── io/               服务端、IO 线程、连接
│   │   ├── protocol/         编解码
│   │   ├── dispatch/         工具分发、批处理、取消、异步任务
│   │   ├── handle/           句柄、租约
│   │   ├── undo/             撤销事务（undo_seam / undo_transaction / dry_run）
│   │   ├── tools/builtin/    工具实现（只读与写分文件：scene_tools / scene_write / …）
│   │   └── metrics/          直方图
│   └── patches/              🩹 对上游的最小补丁，一文件一 patch
│       └── README.md         打/退/重做流程（0001 中文界面补丁已应用）
├── control-plane/            🦀 Rust：把协议变成 LLM 能用的工具
│   ├── crates/
│   │   ├── protocol/         镜像 specs/protocol.toml 的类型
│   │   ├── client/           WS 客户端、重连、批量
│   │   ├── mcp/              MCP server 适配（stdio/SSE）
│   │   └── schema/           工具 schema → LLM function-calling
│   └── Cargo.toml
├── tests/                    ✅ 单测 + 端到端
│   ├── unit/                 纯 Python 单测（不启动引擎，秒级）
│   ├── integration/          Python：真起引擎、真说话（run_engine / test_m1 / ws_client）
│   └── fixtures/             小测试项目（project.godot + 嵌套 main.tscn）
├── examples/                 📖 给人看的示例工程（能跑，可以随便改）
│   ├── demo-project/         最小 3D 场景 + 三条新手任务
│   └── plugin-prototype/     薄插件能/不能做什么（PLUGIN_PROBE_PASS）
├── benchmarks/               📊 性能基准（有回归门槛；b1 空闲 / b4 撤销环）
└── tools/                    🔧 仓库自身的工具（不进产物）
    ├── check-layout.py       校验规则 1–4
    ├── gen-protocol.py       specs/protocol.toml → 两侧常量
    ├── gen-schema.py         specs/tools/*.toml → C++ + Rust（--check 双向幂等）
    ├── onboarding-check.py   起真引擎回放 demo-project 三条任务
    └── pre-commit.py         提交前把上面几条串起来跑（可装成 git hook）
```

`examples/` 与 `tests/fixtures/` 刻意分成两个目录，虽然里面都是 `.tscn`：
夹具的约束是"结构已知，改场景就得改测试期望"，示例的约束是"陌生人能上手，可以随便改"。
合在一起会把"这个场景能不能动"这个最关键的差别抹掉。

这份树里**还有三处与最初设想不同**，写在这里免得下一个人照着空目录去找东西：

- `tests/unit/` 已有**纯 Python 单测**（`run.py`，不启动引擎）；C++ 侧仍靠
  "单 TU 编译 + 真机端到端"验证，没引入 doctest。端到端测试是 Python，
  在 `tests/integration/`。
- `tools/attach-engine.ps1` **不存在**：与引擎的连接现在是手工 `mklink /J`
  （见 §9 的实际命令）。
- `engine/patches/` 里只有中文界面补丁（`0001-editor-zh-hans-supplement.patch`），
  而且至今没被上游合并——它是"不得不改上游时的补丁存放处"，不是常规路径。
  同名 `.md` 与 [ADR 0006](../adr/0006-zh-hans-translation-patch.md) 是 2026-11-29
  补的（此前缺失）；现在 `check-layout.py` 会拦"补丁没有说明/没有 ADR"。

（早先这一节还写着 `event/`、`control-plane/crates/agentctl/` 不存在，两者现在都已落地。）

## 5. "我要加 X，放哪？"决策表

这是最实用的一节。agent 直接查表，人直接查表。

| 我要加… | 放这 | 还要改 | layer |
|---|---|---|---|
| 一个新工具（编辑场景） | `engine/modules/agenthost/tools/builtin/scene_node.cpp` | `specs/tools/scene.toml` 登记 | 3 |
| 一个新工具（读文件） | `.../tools/builtin/fs.cpp` | `specs/tools/fs.toml` | 3 |
| 一个新错误码 | `specs/protocol.toml`（只这里） | 跑 `tools/gen-protocol.py` | 0 |
| 一个新方法名 | `specs/protocol.toml` | 同上 | 0 |
| 一个新事件类型 | `specs/protocol.toml` | 同上 + `event/` 实现 | 2 |
| 修改撤销语义 | `.../undo/` | `docs/07` + `tests/integration/test_m3.py` | 2 |
| 一个新的能力位 | `specs/capabilities.toml` | 工具定义里引用 | 0 |
| 一个新的第三方协议特性 | `.../protocol/` | `docs/05` + `specs/protocol.toml` | 2 |
| 换 socket 实现 | `.../io/` | 只这一层，别动协议 | 2 |
| 一个 MCP 工具名映射 | `control-plane/crates/mcp/` | — | — |
| 一个架构级改动 | `adr/000N-*.md` **先写**，再动代码 | — | — |
| 一个性能优化 | `benchmarks/` 先加基准，再改 | — | — |
| 一条新目录规则 | `specs/layout.toml` | `docs/10` + `check-layout.py` | 0 |
| 一个临时脚本 | **不放仓库**。放 `%TEMP%` 或 `tools/` 并登记 | — | — |

**"临时脚本不放仓库"这条要反复强调。** 仓库里每个 `tmp_xxx.py` 都在降低
agent 的定位准确率——它会以为那是个正式入口。

## 6. agent 视角：它需要什么才不迷路

这是"人和 agent 都能看懂"里更难的一半。agent 的约束和人类不同：

| 人类需要 | agent 需要 |
|---|---|
| 动机、权衡、历史 | 精确路径、确切命令、硬规则 |
| 能容忍"大概在那个目录" | 不能容忍歧义（会自信猜错） |
| 浏览、扫读 | 一次 grep + 一次读，成本敏感 |
| 长文档可接受 | 根入口必须短（否则吃光上下文） |

所以 `AGENTS.md` 的设计原则：

1. **根 `AGENTS.md` ≤ 200 行**。超了就是"什么都想说 = 什么都没说"。
2. **表格优先**。"任务 → 路径"的表比散文有效 10 倍。
3. **硬规则用祈使句 + 后果**：`不要改 engine/godot/**` *（改了就在维护 fork，见 ADR-0001）*。
   带后果的规则更容易被遵守。
4. **给出验证命令**，不只给位置。agent 需要知道自己做对了没有。
5. **不重复 docs 的内容**，只给指针。重复 = 漂移。
6. **每层目录的 README 头部块**是 agent 的"局部地图"——
   它 `ls` 完某个目录后读那个目录的 README 前 12 行就够定位。

### 一个具体例子：agent 想加工具

```
1. 读 AGENTS.md          → 看到"加工具：tools/builtin/ + specs/tools/"
2. ls tools/builtin/     → 看到 scene_node.cpp / resource.cpp
3. 读该目录 README 头部  → layer 3, depends: [protocol, undo], forbidden: [editor]
4. 读 specs/tools/scene.toml → 看到已有工具的参数/能力位/错误码格式
5. 写代码 + 登记 + 跑 check-layout.py + 跑 tests
```

**5 步、无歧义、每步都有确定产物。** 这就是目标状态。
如果 agent 走不到这 5 步，说明目录规则还有洞。

## 7. 反模式（会毁掉这套东西的做法）

| 反模式 | 后果 | 正确做法 |
|---|---|---|
| 目录名叫 `utils/`、`common/`、`core2/` | agent 把所有不相干代码往里塞 | 按"概念"分，不按"方便"分 |
| README 只写"待补充" | 比没有更糟，agent 会以为没规则 | 先写 3 行也可以，但必须有 purpose |
| 同一个常量两处定义 | 必然漂移 | 生成，不手写（见规则 5） |
| 把 `layout.toml` 当装饰不跑 CI | 三个月后过期 | `check-layout.py` 进 pre-commit |
| 允许 `tmp_`、`_old`、`copy of` 文件 | 定位噪声 | CI 直接拒绝这类文件名 |
| 文档写绝对路径 | 挪目录就全废 | 规则 7 |
| 一个文件 3000 行"因为方便" | 无法并行、无法 review、agent 改一处错一片 | 按概念拆，超 1500 行 CI 警告 |
| 目录层级靠"感觉" | 两个人分出两种结构 | 规则 3 的数字上限 |

## 8. 这套规则自己怎么验证

`tools/check-layout.py` 检查项（每条对应上面一条规则）：

| 检查 | 规则 | 失败级别 |
|---|---|---|
| 每个目录在 `layout.toml` 里有条目 | 1 | error |
| 每条 `purpose` 非空且 ≤ 80 字 | 1 | error |
| 目录里有 README.md 且头部块可解析 | 3 | error |
| 头部块与 `layout.toml` 一致（layer/depends/purpose） | 1/4 | error |
| 深度 ≤ 4、宽度 ≤ 15 | 3 | error |
| 文件名不含禁用词、符合大小写规范 | 2 | error |
| 依赖方向合法（扫 `#include` / `use`） | 4 | error |
| 测试路径能镜像到被测路径 | 6 | warn |
| 文件类型在 `file_types` 内 | 3 | warn |
| 单目录文件数 ≤ `max_files` | 3 | warn |
| 单文件 > 1500 行 | 7 | warn |
| 仓库内无绝对路径（`[A-Z]:\\`、`/home/`、`/Users/`） | 7 | error（白名单除外） |
| 错误码/方法名字面量只在生成文件里 | 5 | error |

跑法：

```powershell
python tools/check-layout.py            # 报告
python tools/check-layout.py --strict   # warn 也算失败（CI 用）
```

pre-commit 钩子里挂上，`.pre-commit-config.yaml` 里加一个 `local` 项。

## 9. 如何迁移到新文件夹

你想换个地方开工，步骤就这些（因为规则 7，没有隐藏耦合）：

```powershell
# 1. 移到新位置（或直接在新位置重建结构）
Move-Item D:\GodotAgent D:\AgentForge

# 2. 校验：唯一要重新指定的外部路径
cd D:\AgentForge
python tools/check-layout.py           # 应全绿（内部无绝对路径）

# 3. 重建与引擎的连接（现在用 mklink /J 手工做，attach-engine.ps1 还没写）
cmd /c mklink /J "D:\Godot\modules\agenthost" "D:\AgentForge\engine\modules\agenthost"

# 4. 确认引擎侧接好
Get-Item D:\Godot\modules\agenthost\config.py   # 经 junction 能看到我们的模块
```

**注意**：`attach-engine.ps1` **不存在**（见上面的"四处不同"，实际是五处）。
目前 junction 是手工建的：

```
D:\Godot\modules\agenthost  →(junction)→  <仓库>\engine\modules\agenthost
```

方向是"上游的 modules/ 看到我们的代码"，而不是把上游源码拷进来——所以
`D:\Godot` 的 git 工作树始终干净（`modules/agenthost` 已写进 `.git/info/exclude`）。
把这条固化成一个脚本是待办，不是已完成的事。

## 10. 一句话

> **规则要能被脚本检查，否则不是规则，是愿望。**
> 人和 agent 读同一份 `layout.toml`，所以不会有两个真相。