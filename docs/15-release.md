# 15 · 发布：打包分发与 rebase 演练

这篇只回答两件事：**怎么把它交到别人手里**，以及**上游更新了我们还追不追得上**。
两件都由脚本完成，人只需要看结论。

| 你要做的事 | 一条命令 | 产出 |
|---|---|---|
| 交给别人 / 换台机器用 | `python tools\package.py` | `dist/`（编辑器 + 控制面 + 清单） |
| 上游更新后确认还能跟上 | `python tools\rebase-check.py` | 三种结论之一：干净 / 有冲突 / 模块名被占 |

---

## 1. 打包分发

### 1.1 为什么需要它

用上 agent 需要三件事同时成立：

1. 引擎源码在（`SConstruct` + `version.py` + `modules/` 都在）
2. 我们的模块挂进了引擎（`modules/agenthost` 是指向本仓库的目录联接，或 submodule）
3. 那份二进制**是带模块编出来的**（`modules_enabled.gen.h` 里有 `MODULE_AGENTHOST_ENABLED`）

任何一条不成立，症状都在很深的地方：端口起不来、`tools.list` 是空的、
`--agent-write` 认了但写工具不出现。`package.py --check` 把这三条链路和两条新鲜度
（二进制 vs 模块源码、控制面产物在不在）一次性说清楚，**每条失败都带下一步该敲什么**。

### 1.2 自检（只读，不产出）

```powershell
python tools\package.py --check
```

当前仓库上的真实输出（2026-11-16，`dist/` 已清空时）：

```
✅ 引擎源码            <引擎检出>
✅ 模块挂载            目录联接指向本仓库
✅ 模块被构建系统发现  modules_enabled.gen.h 里有 MODULE_AGENTHOST_ENABLED
✅ 编辑器二进制        <引擎>/bin/godot.windows.editor.x86_64.exe（144.6 MB，构建于 2026-11-16 20:27:32）
✅ 控制台二进制        <引擎>/bin/godot.windows.editor.x86_64.console.exe
✅ 控制面产物          agenthost-mcp、agentctl
⚠️  打包目录登记        dist/ 既不在 .gitignore、也不在 specs/layout.toml 的 skip_dirs
结论：通过，但有 1 个警告
```

两条警告都值得看（第二条只在有人改了 `.cpp` 没重编时出现）：

```
⚠️  二进制新鲜度        二进制落后于源码：engine\modules\agenthost\dispatch\dispatcher.cpp
                        改于 2026-11-16 20:25:59，二进制构建于 2026-11-16 20:25:06
     ↳ 重新构建，否则你测的是旧代码（这种坑最浪费时间）
```

- **二进制新鲜度**：`⚠️` 说明有人改了 `.cpp` 却没重编。这时打出来的包是旧代码——
  最容易浪费时间的坑。要么重编，要么明确知道自己在发旧版。
- **二进制新鲜度**：`⚠️` 说明有人改了 `.cpp` 却没重编。这时打出来的包是旧代码——
  最容易浪费时间的坑。要么重编，要么明确知道自己在发旧版。
- **打包目录登记**：`dist/` 是构建产物，既不进版本库、也不在目录规则里登记。
  见 §1.6 的处理方式。

### 1.3 打包

```powershell
# 前置：控制面先编 release（crate 零第三方依赖，离线可编，约 11 秒）
cd control-plane
cargo build --release --offline -p agenthost-mcp -p agenthost-agentctl
cd ..

python tools\package.py
```

真实输出（同一天）：

```
打包完成
==============================================================================
  MANIFEST.json                                1.4 KB
  README.md                                    3.2 KB
  VERSION.txt                                   998 B
  agentctl.exe                               464.0 KB
  agenthost-mcp.exe                          498.5 KB
  godot.windows.editor.x86_64.console.exe    296.0 KB
  godot.windows.editor.x86_64.exe            144.6 MB
------------------------------------------------------------------------------
  合计                                       145.9 MB   →  dist
```

`dist/` 里每个文件的作用：

| 文件 | 作用 |
|---|---|
| `godot.windows.editor.x86_64.exe` | 带 agent 模块的编辑器，就是普通 Godot |
| `godot.windows.editor.x86_64.console.exe` | 同一个编辑器 + 控制台窗口，**调 agent 时用这个**（能看见引擎日志） |
| `agentctl.exe` | 命令行客户端：`hello / list / call / stats / batch / repl` |
| `agenthost-mcp.exe` | MCP 服务端（stdio），给支持 MCP 的客户端接 |
| `README.md` | 分发包自己的说明：怎么起、`--agent-write` 是什么、第一个例子 |
| `VERSION.txt` | 引擎版本/提交、我们的 `git describe`、二进制构建时间、exe sha256 |
| `MANIFEST.json` | 机器可读：每个文件的大小 + sha256 |

**包里没有**：源码、`tests/`、`benchmarks/`、`control-plane/target/`、`.work/`、任何密钥。
`package.py` 打完会自己扫一遍（正则找 `sk-…`/`ghp_…`/`AKIA…`，并拒绝 `target/`、`.work/` 这类路径），
扫到就删包退出，不会"先发出去再说"。

### 1.4 拿到包的人怎么验

```powershell
# 1) 哈希对不对（VERSION.txt 里有完整 sha256）
Get-FileHash .\godot.windows.editor.x86_64.exe -Algorithm SHA256

# 2) 起引擎
.\godot.windows.editor.x86_64.console.exe --headless --editor --path <工程目录> --agent-port 4141

# 3) 另开终端，问一声
.\agentctl.exe hello
```

`hello` 里 `tool_count` 为 0 就是没通（模块没编进去，或端口连到了别的进程）。
只读档 `tool_count` 是 10 左右，`--agent-write` 档是 20+。

### 1.5 换机器要什么

`package.py` 不写死盘符，按顺序找引擎源码：`--engine` → `GODOT_SRC` → 仓库的兄弟目录
`../Godot` → 仓库内 `engine/godot`。二进制也可由 `GODOT_EXE` / `GODOT_CONSOLE_EXE` 直接指定。
**换台机器只要摆对目录，脚本不用改。**

两条规则值得记住：

- **显式指定的路径不参与"再试试别处"**：`--engine` 或 `GODOT_SRC` 指错了就直接报错退出（exit 2），
  不会悄悄换到兄弟目录。否则"我明明指了 A 仓库，脚本检查的是 B"这种事只能靠事后发现。
- 判定"像不像引擎源码"用的是标志文件（`SConstruct` + `version.py` + `modules/`），
  不靠目录名——把仓库克隆成 `godot-master` 之类的名字不影响任何判断。

打包机本身的依赖：VS 2026（MSVC 14.51）、Python 3.11+、SCons 4.4+、Rust 1.80+。
**接收方一件都不需要**——这正是打包的意义。

### 1.6 `dist/` 的归属问题（已知缺口）

`dist/` 目前**既不在 `.gitignore`、也不在 `specs/layout.toml` 的 `skip_dirs`**。
后果有两个：

- `git status` 会把它显示成未跟踪目录；
- `python tools\check-layout.py` 会把它判成"未登记的目录"（error），校验变红。

当前的处理是：**打包 → 验完 → 删掉 `dist/`**（它随时能重新生成）。
更干净的做法是把 `dist` 加进 `specs/layout.toml` 的 `skip_dirs` 和 `.gitignore`——
这两处属于 `specs/` 的写权限，`package.py` 只提醒不擅自改。

---

## 2. rebase 演练

### 2.1 为什么必须演练

文档从第一天就写着"我们只加模块、不改上游，所以能随时跟上游 rebase"。
**在真演练过之前，这句话是愿望，不是结论。**

演练要回答的只有三个问题：

1. 上游树里有没有 `modules/agenthost`？（有 = 模块名被占，必须改名，这是最贵的失败）
2. `engine/patches/*.patch` 每个还能不能 `git apply --check` 通过？
3. 如果冲突，冲突出在哪个文件、多少行？

### 2.2 一条命令

```powershell
python tools\rebase-check.py                 # 把 upstream/master 浅克隆到临时目录再检查
python tools\rebase-check.py --ref origin/4.8 --keep
python tools\rebase-check.py --mode local    # 离线：在已有检出上只读检查
```

脚本做的事：浅克隆一份**干净上游**到系统临时目录 → 检查模块名冲突 → 逐个
`git apply --check`（只试不落）→ 打印结论 → 默认删掉临时克隆。

克隆要出网。代理按 `--proxy` → `GIT_PROXY` → 引擎检出里已配的 `http.proxy`
的顺序取，取到就以 `git -c http.proxy=…` 只作用于这次克隆，**不写进任何配置文件**。

### 2.3 实测结果（2026-11-16）

```
rebase 演练
==================================================================================
引擎检出      <引擎检出>
补丁数量      1（0001-editor-zh-hans-supplement.patch）
本模块条目数  16（engine/modules/agenthost 顶层）
上游远端      https://github.com/godotengine/godot.git
代理          <代理地址>
克隆到        <临时目录>
正在克隆（浅克隆，首次大约半分钟）…
  克隆结果    已克隆 origin/master（分支 master）
ref→提交      origin/master → 4d0d43b77dd2
与我们的检出  相同（我们 4d0d43b77dd2）
----------------------------------------------------------------------------------
✅ 模块名冲突   上游没有 modules/agenthost（模块名可用）
✅ 0001-editor-zh-hans-supplement.patch   干净应用
     触及 editor/translations/editor/zh_Hans.po (+569/-0)
----------------------------------------------------------------------------------
结论：可以干净地 rebase 到上游。
      上游没有 modules/agenthost，补丁全部匹配。
已删除临时克隆 <临时目录>
```

**硬件事实**（供下次估时间）：浅克隆 `--depth 1` 一份 Godot 工作树约 **443 MB**，
本机走代理 **约 25 秒**（首次手工测 24.9 s，脚本整体约 30 秒）。

### 2.4 已知会冲突的文件

只有一处，而且一定会漂：**`editor/translations/editor/zh_Hans.po`**。

原因：这份 `.po` 由 Weblate 托管维护（上游只收录已翻译条目），每次同步都会重排/追加，
行号上下文必然漂移。补丁是**在文件末尾追加一整块**新条目（+569/−0，不改任何已有条目），
所以：

- 上游没同步中文时 → 干净应用；
- 上游同步过中文时 → 上下文漂移，`git apply --check` 失败（不是我们改错了东西）。

处理顺序（别直接从第一步跳到第三步）：

1. `git apply --check` 失败、但报错只在上下文行 → 用 `git apply -3` 三方合并，冲突处人工看；
2. 合并后确认"新增条目一个不少、已有条目一个没改"（`git diff --stat` 应该是
   `1 file changed, N insertions(+), 0 deletions(-)`）；
3. 如果上游已经把这批串收进 `zh_Hans.po`，那就**删掉对应条目**而不是硬合并——
   重复 msgid 会让 `translation_loader_po.cpp` 的加载行为变得不可预测；
4. 无论如何都要重编一次（`.po` 是在构建期被 `editor/SCsub` 编进 `.gen.cpp` 的，
   不重编等于没打补丁）。

判断"这批串上游收了没有"的方法：在干净上游里
`grep -c '<我们补丁里的某个 msgid>' editor/translations/editor/zh_Hans.po`，
非 0 就说明已经收录。

### 2.5 上游更新后完整重放流程

```powershell
# 1) 拉新上游
git -C <引擎检出> fetch origin
git -C <引擎检出> checkout <新的 commit 或 tag>

# 2) 补丁能不能上（这一步失败就先处理，别急着构建）
python tools\rebase-check.py --ref <新的 commit 或 tag>

# 3) 能上就上，然后重编
git -C <引擎检出> apply <本仓库>/engine/patches/0001-editor-zh-hans-supplement.patch
# 在引擎源码目录：
python -m SCons platform=windows target=editor accesskit=no d3d12=no -j14

# 4) 验：模块还在、工具还在
python tools\package.py --check
python tools\rebase-check.py
```

第 2 步的结论比第 3 步重要：补丁漂移是**信号**（上游动了同一片代码），
没搞清楚就硬合并，等于把上游的决定悄悄丢掉。

---

## 3. 回滚

每一件事都有一步回退，按影响面从小到大：

| 出问题的东西 | 回退 | 副作用 |
|---|---|---|
| `dist/` 打错了 | `Remove-Item -Recurse -Force dist` | 无（随时能重打） |
| 补丁打错了 | `git -C <引擎检出> checkout -- editor/translations/editor/zh_Hans.po` | 需要重编才生效 |
| 上游更新后编不过 | `git -C <引擎检出> checkout <旧 commit>` | 需要重编；上游历史要重新 fetch |
| 模块联接坏了 | `cmd /c rmdir "<引擎检出>\modules\agenthost"`（是 `rmdir` 不是 `del`，删联接不删目标），再重建联接 | 重建后要重跑一次 scons 才会重新生成 `modules_enabled.gen.h` |
| 想彻底不带 agent | 删联接 + 重编 | 得到一份原版 Godot |

**回滚判断线**：能在 10 分钟内回到"上一个能跑的二进制"，才叫有回滚方案。
上面每一行都满足；如果哪次不满足，说明当时改的不只是补丁，要重新审。

---

## 4. 发布检查表

发之前从上往下跑，全绿才发：

```powershell
python tools\check-layout.py                 # 目录规则没被破坏
python tools\gen-protocol.py --check         # 协议生成物是最新的
python tools\gen-schema.py --check           # 工具生成物是最新的
python tools\package.py --check              # 源码/挂载/二进制三条链路
python tools\rebase-check.py                 # 上游还能跟上
cd control-plane; cargo test --workspace --offline; cd ..
python tools\package.py                      # 打包
```

| # | 检查项 | 不过说明什么 |
|---|---|---|
| 1 | 目录规则 PASS | 有人往仓库里塞了没登记的东西 |
| 2 | 协议/工具生成物最新 | 改了 `specs/` 没重生成，引擎与控制面已经不一致 |
| 3 | 三条链路就绪 | 打包出来的东西起不来 |
| 4 | rebase 干净 | 下次跟上游要手工救火 |
| 5 | 控制面测试全绿 | 客户端/协议层有回归 |
| 6 | **二进制新鲜度无警告** | 你正在发一份旧代码 |

第 6 条最容易漏：它是 `package.py --check` 里唯一的 `⚠️` 级别、却真正影响交付正确性的项。

---

## 5. 还没做到的（如实记）

- **`dist/` 未登记进 `skip_dirs`/`.gitignore`**（§1.6），当前靠"打包后删掉"绕过。
- **控制面 release 产物要手工编一次**：`package.py` 只检查不代编。理由是不想让它偷偷触发一次
  cargo（那会把"检查"变成"构建"，时间从 5 秒变成 30 秒，还会在后台刷屏）。缺了就报错并给出命令。
- **只有 macOS/Linux 的产物名是猜的**：`find_binaries` 对非 Windows 平台按 `godot.*.editor.*`
  的模式找，但**没在真机上验证过**，本机只有 Windows 构建。
- **rebase 演练只覆盖"能不能应用"**，不覆盖"应用后行为是否仍然正确"——那要靠
  `tests/integration/` 的端到端回归。补丁只动翻译文件，风险低，但换别的补丁就不成立了。
- **`--mode local` 的可信度**取决于"检出正好在目标 ref 上且工作树干净"，脚本会把这两个前提
  逐条打印出来；不满足时结论只对当前 HEAD 成立。

## 实测记录（2026-11-16，本机）

### 打包

```
python -X utf8 tools\package.py          -> exit 0，耗时 1 秒
```

自检各项全 ✅（引擎源码 / 模块挂载 junction / `MODULE_AGENTHOST_ENABLED` / 编辑器二进制 /
控制台二进制 / **二进制不早于模块源码** / 控制面产物）。曾有 1 个 warn 报 "dist/ 没进 .gitignore"
—— 已修：那条 `dist/` 被我追加时丢了一个换行，和上一行粘成了 `desktop.inidist/`，
`git check-ignore -v dist` 现在返回 `.gitignore:39:dist/`。

产物 7 个文件 **145.9 MB**：`godot.windows.editor.x86_64.exe` 144.7 MB、
`.console.exe` 296 KB、`agenthost-mcp.exe` 498.5 KB、`agentctl.exe` 464 KB、
`MANIFEST.json` 1.4 KB、`VERSION.txt` 990 B、`README.md` 3.2 KB。

**独立可跑已实测**（这是打包唯一有意义的验收）：直接用 `dist\` 里的二进制起引擎，
再用 `dist\agentctl.exe hello` 连上去：

```
dist\godot.windows.editor.x86_64.console.exe --headless --editor --path <工程> --agent-port 4221 --agent-write
dist\agentctl.exe hello --port 4221        -> exit 0
  capabilities    15 个（editor.scene, editor.select, editor.ui.read, editor.ui.write, editor.undo,
                        engine.read, fs.read, fs.write, render.read, resource.read, resource.write,
                        scene.read, scene.write, script.read, undo.inspect）
  tool_count      39
  tools_etag      t1-062da507
```

即：目标机器不需要仓库、不需要 scons、不需要 `D:\Godot`。

### rebase 演练

```
python -X utf8 tools\rebase-check.py --mode clone --proxy http://127.0.0.1:7897 --timeout 900
  -> REBASE_EXIT=0，耗时 102 秒
```

| 检查 | 结果 |
|---|---|
| 浅克隆上游 | 已克隆 `origin/master` → `4d0d43b77dd2`，**与我们的检出一致** |
| 模块名冲突 | ✅ 上游没有 `modules/agenthost` |
| 补丁 `0001-editor-zh-hans-supplement.patch` | ✅ 干净应用（`editor/translations/editor/zh_Hans.po` +569/−0） |

结论：**可以干净地 rebase 到上游**。临时克隆已自动删除。

> 代理：这台机器 GitHub 直连 443 超时，必须带 `--proxy http://127.0.0.1:7897`
> （或设 `GIT_PROXY`；脚本也会读引擎检出里的 `http.proxy`）。

### 事件流（`agent.subscribe` → 通知真的会推）

```
agent.subscribe {"events":["scene.changed"]}
  -> {"subscribed":["scene.changed"],"unavailable":[],"min_interval_ms":0,"ignored":[]}
scene.node.create 建一个节点后，连接上收到：
  {"jsonrpc":"2.0","method":"scene.changed",
   "params":{"added":1,"changed":1,"removed":0,"change_count":2,"seq":1}}
```

`change_count` 是 2 而 `added`/`changed` 各 1 —— 同一帧内多条变更被合并成一条通知，
这正是 `docs/04` 里"同帧合并"的实测证据。
