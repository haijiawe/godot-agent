# 09 · 构建与验证

这份文档的唯一目的：**让你能在自己的机器上，用可复现的命令，把引擎和控制面跑起来，
并且知道每一步"成功"到底证明了什么。**

## 0. 先明确一件事：改引擎是重活

| 你要做的事 | 首次耗时 | 每次增量 | 磁盘 |
|---|---|---|---|
| 第一次完整编译编辑器 | **20–45 分钟** | — | 3–6 GB 中间产物 |
| 改一个 `agenthost` 模块文件 | — | **40–90 秒**（链接占大头） | — |
| 改 `core/` 头文件 | — | 5–15 分钟（大片重编） | — |
| 改控制面（Rust） | — | 3–20 秒 | 200 MB |
| 改控制面（Python 工具） | — | 0 | — |

**所以纪律是：能不碰 `core/` 就不碰。** 这也正是"模块化、不改引擎"这条主线的经济理由，
不只是架构洁癖。

## 1. 前置：把这四样装好

### 1.1 Visual Studio（C++ 工具链）

已装：`D:\Visual Studio`，MSVC **14.51.36231**，VS 18.11.12402.416。

验证：

```powershell
& "C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe" `
  -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 `
  -property installationPath
```

必须选 **"使用 C++ 的桌面开发"** 工作负载，包含：
- MSVC v14.3x x64/x86 生成工具
- Windows 11 SDK（10.0.22621 或更新）
- C++ CMake 工具（可选，用不到）

**不需要** CMake 编引擎（Godot 用 SCons）。

### 1.2 Python（跑 SCons 构建脚本）

现状有两个可用解释器：

| 解释器 | 路径 | 建议 |
|---|---|---|
| 3.14.5 | `C:\Users\Administrator\AppData\Local\Python\pythoncore-3.14-64\python.exe` | ⚠️ 太新，SCons 兼容性有风险 |
| 3.12.13（uv 管理） | `%APPDATA%\uv\python\` 下 | ✅ **用这个** |

**为什么不用 3.14**：SCons 的 `SCons.Tool.msvc` 依赖的 `mklink`/`vswhere` 探测和
`distutils` 残留在不同版本上行为不同；Godot 官方 CI 用的是 3.11/3.12。
这不是理论风险——`methods.py` 里有若干 f-string 与 `subprocess` 调用对版本敏感。

找到 3.12 的确切路径：

```powershell
uv python list --only-installed
# 或
Get-ChildItem "$env:APPDATA\uv\python" -Directory | Select-Object Name
```

把它记成 `$PY`：

```powershell
$PY = "$env:APPDATA\uv\python\cpython-3.12.13-windows-x86_64-none\python.exe"
& $PY --version
```

### 1.3 SCons

```powershell
& $PY -m pip install --upgrade pip
& $PY -m pip install "scons==4.8.1"
& $PY -c "import SCons; print(SCons.__version__)"
```

固定版本号，不要 `pip install scons` 拿最新——SCons 小版本升级曾经破坏过
Godot 的构建（`env.AddMethod` 签名变更）。

### 1.4 确认磁盘与内存

```powershell
Get-PSDrive C,D | Select-Object Name,@{n='FreeGB';e={[math]::Round($_.Free/1GB,1)}}
```

- **D 盘至少 15 GB 空闲**（当前约 23.6 GB，够一次全量 + 一次增量）
- 内存 32 GB 完全够；20 逻辑核可以 `-j20`，但**首次建议 `-j12`**，
  因为 MSVC 的 `cl.exe` 每个实例峰值 1.2–1.8 GB，`-j20` 峰值可能到 30 GB 触发换页，
  反而更慢。

## 2. 编译引擎（第一次）

### 2.1 环境准备

```powershell
# 让 scons 能找到 cl.exe —— 用 VS 的开发者环境脚本最稳
& "D:\Visual Studio\VC\Auxiliary\Build\vcvars64.bat"
# 注意：这条只在 cmd 里有效。PowerShell 里用下面这个变通：
```

PowerShell 里推荐直接跑 `cmd /c`：

```powershell
cmd /c "`"D:\Visual Studio\VC\Auxiliary\Build\vcvars64.bat`" && set" |
  ForEach-Object {
    if ($_ -match '^([^=]+)=(.*)$') { Set-Item -Path "env:$($matches[1])" -Value $matches[2] }
  }
cl.exe 2>&1 | Select-Object -First 2
```

看到 `Microsoft (R) C/C++ 优化编译器 版本 19.51...` 就对了。

### 2.2 全量构建（编辑器，开发版）

```powershell
cd D:\Godot
& $PY -m SCons platform=windows target=editor dev_build=yes -j12
```

**参数逐个解释**（都从 `SConstruct` 核实过）：

| 参数 | 取值 | 作用 / 为什么这么选 |
|---|---|---|
| `platform=windows` | — | 目标平台 |
| `target=editor` | `editor`/`template_debug`/`template_release` | `editor` 才有编辑器 UI 和 `EditorUndoRedoManager`——**你的整个方案依赖它** |
| `dev_build=yes` | yes/no | 开 `DEBUG_ENABLED`、断言、`ERR_FAIL` 详细信息。**开发期必须开**，代价是慢 15–25% |
| `-j12` | 1..20 | 并行任务数。首次 `-j12`，增量可以 `-j20` |
| `lto=none`（默认） | none/thin/full | **别开**。LTO 让链接从 90 秒变 10+ 分钟，开发期毫无收益 |
| `debug_symbols=no`（默认） | yes/no | 保留默认。要调试崩溃再单独编一次带符号的 |
| `tests=yes`（可选） | yes/no | 需要跑引擎自带 doctest 时加，会多编 187 个测试文件 |

**不要**加的：`profiler=tracy`（除排性能时）、`use_mingw=yes`、`target=template_*`。

### 2.3 首次构建会看到什么

```
scons: Reading SConscript files ...
Building for architecture x86_64
...
[ 12%] Compiling scene/main/node.cpp ...
...
[100%] Linking bin\godot.windows.editor.x86_64.exe
```

进度条会**卡在 0% 很久**（前置生成 `glsl`/`gles3` 着色器头、`scu` 合并单元），
这是正常的。

产物：

| 文件 | 说明 |
|---|---|
| `bin\godot.windows.editor.x86_64.exe` | 主程序，**约 180–260 MB**（dev_build 更大） |
| `bin\godot.windows.editor.x86_64.console.exe` | 控制台版，**调 agent 时用它看日志** |

### 2.4 验证"编译成功"到底证明了什么

| 检查 | 命令 | 证明 |
|---|---|---|
| 文件存在且够大 | `Get-Item bin\godot.windows.editor.x86_64.exe` | 链接完成 |
| 能启动 | `.\bin\godot.windows.editor.x86_64.console.exe --version` | 依赖 DLL 齐全、入口正常 |
| 版本串正确 | 应输出 `4.8.beta...` | 编的是这份源码不是旧二进制 |
| 编辑器能开 | 双击或 `--editor --path <某测试项目>` | UI 子系统、渲染初始化 OK |
| 模块被编进去 | 启动日志里搜 `agenthost`（M1 之后） | 你的代码真的进了二进制 |

**注意**：`--version` 能跑 **不代表** 你的模块正确——它只证明引擎核心完好。
模块级验证需要 M1 之后的日志与 `tools.list` 响应。

## 3. 编译你的模块（增量）

`agenthost` 作为 `engine/modules/agenthost` 被 SCons 自动发现（靠 `config.py` 的
`can_build()`）。所以**连"注册"都不用改**——这是选模块路线的又一个好处。

改一个 `.cpp`：

```powershell
cd D:\Godot
& $PY -m SCons platform=windows target=editor dev_build=yes -j20
```

预期 40–90 秒（编译 1 个目标 + 链接 200 MB 可执行文件）。**链接是瓶颈，不是编译。**

改一个 `.h`（被 3 个 cpp 包含）：

```powershell
# 同上，30 秒–2 分钟
```

改 `core/` 里的头文件 → 5–15 分钟。**这就是"别碰 core"的量化理由。**

### 3.1 加速手段（按性价比排序）

| 手段 | 收益 | 代价 |
|---|---|---|
| `limit_transitive_includes=yes` | 减少 20–40% 的重编量 | 偶尔需要清理后全量 |
| ccache（`sccache` 更好） | 增量 2–5× | 要装，配置 `CC`/`CXX` 包装 |
| `-j20` 增量 | 15% | 内存峰值高 |
| Unity/SCU 构建（Godot 内建） | 首次快，增量慢 | **增量反而变慢**，不适合开发期 |
| `dev_build=no` | 快 20% | 丢了断言和详细错误，**不要** |

建议装 `sccache`：

```powershell
winget install Mozilla.sccache
# 然后给 scons 传 CC/CXX 包装，或设 SCCACHE_DIR
```

### 3.2 单 TU 快速验证（改完先别跑 scons）

改一个 `.cpp` 就全量链接一次要 40–90 秒；子代理并行时更糟——**几个 scons 同时跑会互相
抢 `bin/obj` 与链接目标，谁都不干净**。所以"只在改动的文件上验编译"是必需的：
一个 TU 3–8 秒，出结果快一个数量级。

`scons -n` / `--debug=presub` 都**不给**展开后的命令行（只打印 `${TEMPFILE("$CXX ...")}` 模板），
所以这条路只能手工拼。共用脚本 `tu.ps1`（放在 `%TEMP%`，不进仓库）：

```powershell
& "$env:TEMP\tu.ps1" -File <GODOT_SRC>\modules\agenthost\dispatch\dispatcher.cpp
& "$env:TEMP\tu.ps1" -File <...>\io\ws_server.cpp -Threads:$false    # 关掉线程宏
& "$env:TEMP\tu.ps1" -File <...>\tools\builtin\editor_tools.cpp -NoTools  # 非编辑器构建
```

参数：`-File`（必填）、`-NoTools`（去掉 `TOOLS_ENABLED`/`DEBUG_ENABLED`，验 template 分支）、
`-Threads`（**默认开**，加 `-Threads:$false` 关）。

**默认宏**：`TOOLS_ENABLED`、`DEBUG_ENABLED`、`MODULE_WEBSOCKET_ENABLED`、
`MODULE_JSONRPC_ENABLED`、`THREADS_ENABLED`、`UNICODE`、`_WIN32`、`_WINDOWS`、
`VULKAN_ENABLED`、`GLES3_ENABLED`。
**编译参数**：`/std:c++17 /Zc:__cplusplus /EHsc /utf-8 /bigobj /MD /O1 /W3`。
**include**：引擎根、`modules`、`platform/windows`、`modules/agenthost`。
产物 `<TEMP>\tu_<name>.obj`、日志 `<TEMP>\tu_<name>.log`。

#### 两个必须记住的宏

1. **`/DTHREADS_ENABLED` 不能漏**。`SConstruct` 在 `env["threads"]`（默认开）时定义它。
   漏掉之后单 TU 编译出来的是一份"无线程无锁"的引擎：`Thread::start()` 变空函数、
   `Mutex` 变空操作——**线程代码"编过了"是假象**，真构建里才炸。
2. **`/Dutf-8` 不能漏**：本机代码页 936，无 BOM 的 UTF-8 中文会被按 GBK 解释，
   GBK 双字节吞掉后面的 `"` → `C4819` + `C2001: 字符串字面量中的换行符`。

#### 退出码三态（别把工具故障读成代码问题）

| `TU_EXIT` | 含义 | 该做什么 |
|---|---|---|
| `0` | 编译通过（`TU_ERRORS=0`） | 看 `TU_WARNINGS` 是否来自本工程（引擎头文件的 C4244/C4305 可以忽略） |
| `1` | 真编译错误 | 看 `TU_LOG` 里的 `error C`，修代码 |
| `99` | **工具链坏了**（`TOOLCHAIN_BROKEN`：vcvars64 或 `cl` 起不来） | 先修环境，**别看代码** |

历史教训：脚本曾硬编码 `cl.exe` 的版本目录（`14.50.35717`），机器升到 `14.51.36231`
之后对**任何文件**都返回非 0，而日志里一条 `error C` 都没有。现在脚本让
`vcvars64.bat` 自己把 `cl` 放进 PATH，并且先自检、起不来就回 99。

#### 单 TU 的边界（它证明不了的事）

`tu.ps1` 模拟不了引擎的 `/permissive` 设置，所以含 `_bind_methods` 的文件
（`register_types.cpp`、`agent_runtime.cpp`）会报
`C2440 reinterpret_cast ... __UnexistingClass` / `C2512 MethodBindTR` —— **假错**，
不是代码问题，必须以整体 scons 构建为准。同理它不做链接，验不了符号缺失。

所以流程是：**单 TU 过 → 整体 scons 一次 → 真机跑测**。单 TU 只用来省掉"改一行编错三分钟"的浪费。

## 4. 控制面构建

### 4.1 Rust 侧

```powershell
cd D:\GodotAgent\control-plane
cargo build            # debug
cargo build --release  # 发布
cargo test
```

首次约 1–3 分钟（拉依赖），之后 3–20 秒。
**注意代理**：cargo 需要网络拉 crates。若直连超时：

```powershell
$env:HTTP_PROXY  = "http://127.0.0.1:7897"
$env:HTTPS_PROXY = "http://127.0.0.1:7897"
```

（这台机器上 GitHub/crates.io 直连 443 超时，系统代理在 `127.0.0.1:7897`。
git 侧已给 D:\Godot 配了 repo-local `http.proxy`。）

### 4.2 Python 侧

```powershell
cd D:\GodotAgent\control-plane
uv venv
uv pip install -e ".[dev]"
pytest
```

## 5. 端到端验证（这才是真正的"能跑"）

分五级，**每一级都必须亲眼看到**，不能靠推断：

### L1 · 引擎能启动

```powershell
& "D:\Godot\bin\godot.windows.editor.x86_64.console.exe" --version
# 期望：4.8.beta.<hash>
```

### L2 · 模块加载

```powershell
& "D:\Godot\bin\godot.windows.editor.x86_64.console.exe" --headless --quit 2>&1 |
  Select-String -Pattern "agenthost|AgentHost"
# 期望：模块注册日志（M1 起）
```

### L3 · 端口在听

```powershell
# 引擎侧（另一个窗口）。--agent-write 只有在要测写操作时才加（见 L5）。
& "...\godot.windows.editor.x86_64.console.exe" --editor --path D:\some-test-project `
    --agent-port 4141 --agent-token dev
# 只读档（默认）：能读场景，写工具在 tools.list 里根本不出现
# 编辑档：追加 --agent-write，且前提是撤销服务可用（否则写工具仍不出现）

# 验证
Test-NetConnection 127.0.0.1 -Port 4141
```

端口没起来的两种常见原因：①上一次的引擎进程没死干净还占着 4141（Windows 上
`godot.windows.editor.x86_64.console.exe` 会派生一个 `.exe` 子进程，只杀包装进程不够，
要 `taskkill /PID <pid> /T /F`）；②端口被占时引擎日志会给
`ERROR: agenthost: cannot listen on 127.0.0.1:4141`，此时客户端连上的是**旧进程**，
后续结论全是错的。

### L4 · 协议握手 + 一个真实工具

```powershell
# 一次性全跑（起引擎 → 握手 → 读场景树 → 收尸），这是 CI 用的那条
& $PY tests\integration\run_engine.py `
    --exe D:\Godot\bin\godot.windows.editor.x86_64.console.exe --port 4141
# 期望：通过 125 / 失败 0 / 警告 0，且收尸干净（remaining 0、端口归还、exe 未锁）

# 不启引擎、只验客户端逻辑（1 秒级，改断言时先跑这个）
& $PY tests\integration\test_m1.py --self-test
# 期望：通过 133 / 失败 0 / 警告 0（含 6 条负向对照）
```

手工单步调的话用仓库里的客户端：

```powershell
& $PY -c @"
import sys; sys.path.insert(0, r'D:\GodotAgent\tests\integration')
from ws_client import WSClient, JsonRpcClient
c = WSClient('127.0.0.1', 4141, timeout=10); c.connect()
rpc = JsonRpcClient(c)
print(rpc.call('agent.hello', {'protocol_version': 1, 'requested_capabilities': ['scene.read']}))
print(rpc.call('tools.call', {'name': 'scene.tree.get', 'args': {'depth': 2}}))
c.close()
"@
# 期望：hello 回 capabilities/mode/tool_count/tools_etag；tree.get 回真实节点
```

> `agentctl`（`cargo run --bin agentctl`）**还没实现**，别照着老版本的文档敲。
> `control-plane/crates/agentctl` 是路线图上的东西（docs/11 M6）。

### L5 · 写操作 + 撤销（最关键的一级）

**这一步必须用真机，且必须带 `--agent-write`。** headless 也能测（编辑器单例照样存在）。

```powershell
# 1. 起引擎（写模式）
$exe = 'D:\Godot\bin\godot.windows.editor.x86_64.console.exe'
$p = Start-Process $exe -ArgumentList @('--headless','--editor','--path',
     'D:\GodotAgent\tests\fixtures','--agent-port','4141','--agent-write') -PassThru

# 2. 打开场景 → 创建节点 → 撤销
& $PY -c @"
import sys; sys.path.insert(0, r'D:\GodotAgent\tests\integration')
from ws_client import WSClient, JsonRpcClient
c = WSClient('127.0.0.1', 4141, timeout=20); c.connect()
rpc = JsonRpcClient(c)
caps = ['scene.read','engine.read','scene.write','editor.scene','editor.undo']
rpc.call('agent.hello', {'protocol_version': 1, 'requested_capabilities': caps})
call = lambda n, a: rpc.call('tools.call', {'name': n, 'args': a}).get('result') or {}
print(call('editor.scene.open', {'path': 'res://main.tscn'}))
root = call('scene.tree.get', {'depth': 1})['nodes'][0]['handle']
print('create ->', call('scene.node.create', {'type': 'Node3D', 'name': 'Probe', 'parent': root}))
print('undo   ->', call('editor.undo', {'steps': 1}))
c.close()
"@

# 3. 收尸（必须 /T，否则子进程活下来继续占端口、锁 exe）
taskkill /PID $p.Id /T /F
```

期望：`create` 回 `handles`/`paths`（`paths` 里是 `/root/Main/Probe` 这种逻辑路径）；
`undo` 回 `undone=1` 且 `action_names=["[agent] 新建 Node3D"]`；再 `scene.tree.get` 时
`Probe` 已消失、场景回到打开时的样子。

**L5 通过 = 整个架构成立。** 它同时证明了：
- 主线程编组正确（`Thread::is_main_thread()` 断言没被触发）
- UndoRedo 接入正确（do/undo 成对登记、顺序对）
- 句柄模型可用（`ObjectID` 包在 lease 里，撤销后句柄自然失效）
- 协议字段无错位（`handle`/`path`/`undo_seq` 都对得上）

**实测（2026-11-16，headless，`D:\Godot\bin` 的 custom_build）**：
创建 `AgentProbe`(handle 8) → `signal.connect` → `reparent` 到 `Group` → 连撤 3 步
（`[agent] 移动 AgentProbe` / `[agent] 连接信号 tree_entered` / `[agent] 新建 Node3D`）→
节点消失、场景恢复 7 个节点。

## 6. 回归测试怎么跑

四层，从快到慢。改断言时只跑第 1 层（秒级），提交前跑 2+3，动到协议/性能才跑 4。

```powershell
# 1. 客户端自测：不启引擎，假服务器跑全部断言逻辑（秒级）
& $PY tests\integration\test_m1.py --self-test      # 只读链路 133 条
& $PY tests\integration\test_m3.py --self-test      # 写链路 + 撤销

# 2. 真机端到端（起引擎、握手、跑真工具、收尸）
& $PY tests\integration\run_engine.py `
    --exe D:\Godot\bin\godot.windows.editor.x86_64.console.exe --port 4141
& $PY tests\integration\run_engine.py `
    --exe D:\Godot\bin\godot.windows.editor.x86_64.console.exe --port 4141 --agent-write

# 3. 控制面（Rust，离线也能跑）
cd control-plane; & $CARGO test --workspace --offline
# 期望：153 passed（protocol 12 + schema 18 + client 56 + mcp 45+2 + 其它）

# 4. 引擎自带测试（187 个文件，doctest；很慢，平时不用跑）
& $PY -m SCons platform=windows target=editor tests=yes dev_build=yes -j12
.\bin\godot.windows.editor.x86_64.console.exe --test
```

> **注意**：`engine/modules/agenthost` 里目前**没有** doctest 单测（`SCsub` 里的
> `if env["tests"]` 分支还没接）。所以 `tests=yes` 只跑引擎自己的测试，不覆盖我们的模块——
> 我们的覆盖全靠上面第 1、2 层。这一条别照着旧文档想当然。

性能基准在 `benchmarks/`：`python benchmarks\run.py --suite quick`（工具还在补齐，
以那个目录的 README 为准）。**CI 门槛**：任一性能指标退化 > 20% 失败；任一验收项失败失败。

## 7. 常见故障（Windows 特有，都是真实会碰到的）

| 症状 | 原因 | 处理 |
|---|---|---|
| `cl.exe not found` | 没跑 vcvars | 见 2.1 |
| `LINK : fatal error LNK1104: 无法打开文件 ...exe` | 进程还开着/杀软锁定 | 关掉引擎，`Get-Process godot*` 杀掉，或临时排除 bin 目录 |
| `MSB...` / `vswhere` 报错 | VS 装在非默认路径 | `set VSINSTALLDIR=D:\Visual Studio`，或给 scons 传 `vs_path` |
| 编译到一半 `C1060: 编译器堆空间不足` | `-j20` 内存打爆 | 降到 `-j10` |
| `failed to create directory bin` | 权限（这台机器曾有 ACL 问题） | 该目录曾被 ACL 修过；若复现，重跑 ACL 诊断脚本 |
| `scons: *** [bin\...] Error 112` | 磁盘满 | 清 `D:\Godot\.sconsign.dblite` + 中间产物 |
| 链接超慢且内存狂涨 | 开了 `lto` | 确认 `lto=none` |
| 模块代码没生效 | SCons 缓存了文件列表 | `Remove-Item .sconsign.dblite`，再编 |
| `python.exe` 版本太新报语法/API 错 | 用错解释器 | 强制用 3.12 的绝对路径 |
| 拉依赖超时 | 代理 | 见 4.1 |

## 8. 源码树的两个现实约束

### 8.1 这是浅克隆（`depth=1`）

`git log` 只有 1 条提交。影响：

- **不能** `git rebase upstream/master`（没有共同祖先之外的引用）
- 不能看历史、不能 `git bisect`
- 你的 patch 纪律要靠**独立文件**而不是 git 分支技巧

补齐历史的方法（需要约 3–4 GB 和几十分钟）：

```powershell
cd D:\Godot
git fetch --unshallow origin
```

**建议做**：没有历史时，"上游改了某文件，我的 patch 冲突了"会变成手工对比。
有历史才能 `git rebase` 自动三方合并。等 M1 通了你就会频繁遇到这个。

### 8.2 你的目录里有别人的东西

`D:\Godot` 下有两个引擎发行目录（`Godot_v4.8-beta1_win64.exe\`、
`Godot_v4.8-dev6_win64.exe\`），已写入 `.git/info/exclude`。

**不要** `git clean -xdf`——那会删掉它们，也会删掉你辛苦编出来的 `bin/`。
真要清理用：

```powershell
git clean -xdf -e bin -e "Godot_v4*"
```

## 9. 一页速查

```powershell
# 一次性的
& $PY -m pip install "scons==4.8.1"
cmd /c "`"D:\Visual Studio\VC\Auxiliary\Build\vcvars64.bat`" && set" | % { if ($_ -match '^([^=]+)=(.*)$') { Set-Item "env:$($matches[1])" $matches[2] } }

# 首次全量
cd D:\Godot; & $PY -m SCons platform=windows target=editor dev_build=yes -j12

# 日常增量
cd D:\Godot; & $PY -m SCons platform=windows target=editor dev_build=yes -j20

# 跑引擎（带 agent 监听）
.\bin\godot.windows.editor.x86_64.console.exe --editor --path <项目> --agent-port 4141 --agent-token dev

# 控制面
cd D:\GodotAgent\control-plane; cargo run --release
```