<!--
dir
purpose: 仓库自身的工具（校验/生成/挂载）；不进产物、不被引擎加载
owner: root
layer: 5
depends: [specs]
forbidden: []
-->
# tools/ — 仓库工具

这些脚本**不参与引擎构建、不进产物**。它们是给人和 agent 用的护栏与生成器。

## 现有

| 脚本 | 作用 | 什么时候跑 |
|---|---|---|
| `check-layout.py` | 校验目录规则：layout.toml ↔ 磁盘 ↔ 各目录 README 头部块 ↔ 依赖方向 | 每次改动后、CI、提交前 |
| `gen-protocol.py` | `specs/protocol.toml` → `errors.gen.h`（错误码/方法名/事件名常量）+ Rust（`--rust`） | 改完 `protocol.toml` 后、CI、提交前 |
| `gen-schema.py` | `specs/tools/*.toml` → `crates/schema/src/tools.gen.rs`（Rust 静态表）+ `tools.json`（`--json`） | 改完工具契约后、CI、提交前 |
| `package.py` | 自检"引擎源码 + 模块挂载 + 二进制"三条链路，然后打出 `dist/` 分发包 | 发版、给别人试用、换机器 | 
| `rebase-check.py` | 浅克隆上游，验证模块名不冲突、`engine/patches/*.patch` 都能干净应用 | 上游更新后、发版前 |
| `pre-commit.py` | 提交前机械检查：目录规则 + 两份生成物 + Python 语法 + 禁用文件 + cargo test | 每次提交前（可装成 git hook） |
| `self-dev.py` | 自开发闸门：一次跑完全部非真机检查；`rust` 单独看 Rust 失败；`bundle` 生成离线 git bundle；`github --push` 显式推远端 | agent 改完自身代码、提交前、需要备份时 |
| `onboarding-check.py` | 起真引擎，按 `examples/demo-project/README` 回放三条新手任务（读/改/建+撤销） | 改 README/示例/工具面后，验证陌生人照文档能跑通 |

```powershell
python tools\check-layout.py              # 报告；有 ERROR 退出码 1
python tools\check-layout.py --strict     # WARN 也算失败（CI 用）
python tools\check-layout.py --quiet      # 只在失败时说话

python tools\pre-commit.py                # 逐项跑六项检查；任一 FAIL 退出码 1
python tools\pre-commit.py --skip-rust    # 跳过最慢的 cargo test（约 2 秒跑完）
python tools\pre-commit.py --quiet        # 只打印失败项
```

`pre-commit.py` 刻意**不带** `-D warnings`／`--strict` 这类"零容忍"开关：一条检查
如果经常报假警报，人就会开始无视它。它的目标只是"几秒内证明结构没漂"——真机行为
由 `tests/integration/run_engine.py` 守，那需要 Windows + 自建引擎二进制，所以
**不在 CI 里跑**（理由写在 `.github/workflows/ci.yml` 的头部注释里）。

## self-dev.py — agent 给自己改代码后的闸门

```powershell
python tools\self-dev.py check       # 目录/两份生成物/Python 单测/集成自检/cargo test
python tools\self-dev.py rust        # 只看 Rust workspace 的完整失败
python tools\self-dev.py status      # HEAD/分支/工作树/远端
python tools\self-dev.py bundle      # dist\backup-YYYYmmdd-HHMMSS.bundle（离线）
python tools\self-dev.py github      # 只看远端；没有就打印配置命令
python tools\self-dev.py github --push   # 显式推送当前分支到 origin
```

`check` 不启动引擎：真机回归（M1/M3/P5/T3/game…）仍要按 `AGENTS.md` §3 用
`run_engine.py` 跑。Rust 失败时脚本不会自动改代码，只把第一条失败留在 stdout，
并给出"先看契约还是先看实现"的顺序；真正的修复仍由 agent 读代码完成。
`bundle` 不联网、不读 token；`github --push` 才走 `git push`，凭据由 git 自己管理。

```powershell
python tools\onboarding-check.py --exe <console.exe> --port 4341
python tools\onboarding-check.py --exe <console.exe> --quiet   # 只回显子进程尾部
```

它只做三件事：拼 `tests/integration/run_engine.py --tests onboarding` 的命令、
传给 demo-project、把子进程退出码原样返回。起引擎/收尸/找 exe 都不在这里复制，
否则两份实现迟早分叉。当前真机：18 PASS / 0 FAIL / 1 WARN（headless 截图预期），
端到端约 8 秒（含引擎启动 2.3 秒与收尸）。

```powershell
python tests\unit\run.py                  # 纯 Python 单测，不启动引擎，秒级
python tests\unit\run.py test_paths.py    # 只跑一个文件
```

`tests/unit/` 的断言覆盖路径归一、JSON-RPC 数字类型、WebSocket 帧头、schema
生成器；它不能替代真机集成测试，只负责把"改动规则/编码时的即时反馈"从几十秒
压到一秒内。

```powershell
python tools\gen-protocol.py              # 生成/覆盖 engine\modules\agenthost\protocol\errors.gen.h
python tools\gen-protocol.py --check      # 只校验，不一致退出码 1（CI 用，不写文件）
python tools\gen-protocol.py --rust       # 额外生成 control-plane\crates\protocol\src\generated.rs
```

`gen-protocol.py` 幂等：**内容不变就不写文件**（比较时剔除"生成时间"那一行），
所以 `--check` 连跑两次都通过，`git status` 不会因为时间戳变脏。

## gen-schema.py — 工具契约的唯一真相

`specs/tools/*.toml`（`scene` / `resource` / `editor_ui` / `runtime` / `logs` / `script` / `animation` / `tilemap` / `audio` / `material` 十个文件，114 个工具、310 个参数）
里写着每个工具的参数名、类型、上下界、默认值、能力位、tier、可能返回的错误码。
`gen-schema.py` 把它生成成 Rust 侧静态表：

```powershell
python tools\gen-schema.py            # 生成 control-plane\crates\schema\src\tools.gen.rs
python tools\gen-schema.py --check    # 只校验；不一致退出码 1，并指出第几行不同
python tools\gen-schema.py --json     # 额外生成 control-plane\crates\schema\tools.json
```

**改工具契约只改 `specs/tools/*.toml`**，然后跑一次生成。不要手改 `tools.gen.rs`：
引擎侧 C++ 有另一份手写参数表，Rust 侧再手写第三份，就一定会漂移——而漂移的表现是
`tools.schema` 告诉 agent 的参数边界与引擎实际执行的不一致，双方都不报错，只是结果不对。

生成器顺手做了几件"spec 写错就立刻失败"的事（比生成一份看起来能用的表好）：

| 检查 | 为什么 |
|---|---|
| 工具名点分且全局唯一 | 重名 = 两份定义静默覆盖 |
| `tier` ∈ T1/T2/T3 | 层级决定权限与实现要求 |
| `undo=true` 必须 `dry_run=true` | docs/07：没有预演的写操作不许进门 |
| `enum` 必须有 `values`，且 `default` 在 `values` 里 | 否则客户端传一个永远不合法的默认值 |
| `min`/`max` 只给 int/float，且 `min ≤ default ≤ max` | 越界边界等于没有边界 |
| 每个参数 `description` 非空 | 空描述 = 给 LLM 的空指针，它会照类型瞎猜 |
| 工具声明的错误码名必须在 `protocol.toml` 里 | 拼错的错误码会让 schema 承诺一个不存在的错误 |

`--check` 不只说"过期了"，会打印首个差异行号与该行新旧内容，直接指着改。
`--json` 产物需要 `specs/layout.toml` 的 `control-plane/crates/schema` 条目允许 `.json`
（当前只允许 `.rs`/`.toml`/`.md`，故默认不生成，否则 `check-layout.py` 会有一条 WARN）。

## package.py / rebase-check.py — 这两个只管"能不能交付"

```powershell
python tools\package.py --check     # 三条链路自检（只读）：源码 / 模块挂载 / 二进制
python tools\package.py             # 产出 dist\（编辑器 + agentctl + agenthost-mcp + 清单）
python tools\package.py --out build\pkg   # 换产出目录

python tools\rebase-check.py              # 浅克隆上游，验证补丁还能不能干净应用
python tools\rebase-check.py --mode local # 不联网，在已有检出上只读检查
```

`package.py --check` 的三条链路是"能跑起来"的最小充分条件，缺一条都会在很深的地方
失败（端口起不来 / `tools.list` 是空的 / `--agent-write` 没效果）。它把失败提前到
一条命令里，并且每条都带下一步该敲什么。

`rebase-check.py` 存在的理由：**"我们能跟上游 rebase"在真演练过之前只是愿望**。
它不改任何东西——克隆落在临时目录，检查用 `git apply --check`（只试不落）。

详细步骤见 [../docs/15-release.md](../docs/15-release.md)。

## 计划中

| 脚本 | 作用 | 里程碑 |
|---|---|---|
| `mount-engine.ps1` | 把上游源码挂到 `engine/godot`（submodule 或目录联接两种模式） | M0 |
| `run-bench.ps1` | 编译 release + 跑 benchmarks + 对比基线 | M4 |
| `gen-tools-cpp.py` | `specs/tools/*.toml` → 引擎侧 C++ 参数表（替换手写那份，最终让引擎与 Rust 同源） | M2 |

## 写一个新脚本的规则

1. **Python 3.11+，只用标准库**（`tomllib` 已在标准库）。不引入 pip 依赖。
2. **失败必须给可执行的下一步**，不能只说"检查失败"。
3. **幂等。** 跑两次和跑一次结果一样。
4. **不修改引擎侧源码**（除了明确的生成器，且生成物带 `// GENERATED, DO NOT EDIT` 头）。
5. **不进 `engine/godot/`**，不在那里留任何痕迹。

## 为什么用 Python 而不是 Rust

这些脚本要**改得快、改得频繁、由人和 agent 都读得懂**。
它们不在关键路径上，性能无所谓；而 `tomllib` 让读 TOML 零成本。
Rust 留给控制面（[../adr/0004](../adr/0004-rust-control-plane.md)）。

## 反模式

- ❌ 脚本里硬编码绝对路径（`check-layout.py` 会扫 `specs/`、`tools/` 等目录）
- ❌ 一个脚本干三件事（拆开，各自带 `--help`）
- ❌ 自动改写 `specs/` 却不打印 diff
