<!--
dir
purpose: 项目根：人和 agent 的入口（README / AGENTS / HANDOFF）与元配置
owner: root
layer: 0
depends: []
forbidden: []
-->
# 交接说明 —— 新会话从这里开始

这份文件是**给下一个会话（人或 agent）的第一份读物**。它只写"现在真实是什么样、
从哪继续、怎么验证"。设计理由在 `docs/`，硬规则在 `AGENTS.md`，这里不复述。

最后更新：2026-11-30（P14：节点组 / PackedScene 实例化 / `scene.signal.emit` / `scene.save` / `scene.new`；同时补 `tools/self-dev.py` 自开发闸门与离线备份）。P9/P10 已提交 `2be8e48`、`e2d9a97`；P11 已提交 `5429040`；P12 已提交 `c18bacf`；P13 已提交 `56c553f`；P14 已提交 `ddc47d3`。

> **v1 已冻结**：tag `v1-final`。v2 从零原生重构在 GitHub 分支 `v2` 上启动，
> 当前已有计划、G0 契约与功能规格，但尚未开始实现。v2 的状态与下一步见
> [V2-HANDOFF.md](V2-HANDOFF.md)；本文件继续描述 v1。

---

## 0. 一分钟现状

引擎内模块（C++）+ Rust 控制面 + Python 验证脚本，**全部已落地并在真机上跑通**：

- 工具面 **114 个 / 310 个参数**，规格里的每一个都真机可见、可用。
- 十四套真机集成测试全绿：**M1 331 / M3 143 / UI 122 / T3 138 / P1 96 / M4 79 / game 79 / runtime 64
  / batch 81 / logs 39 / script 106 / P5 366 / lifecycle 20 / onboarding 18**，0 失败（T3 / logs / script / onboarding 各 1 条已知 WARN）。
- 纯 Python 单测 **23 条**（`tests/unit`，秒级）；基准 `b1_idle` p50 1 / p95 3 / max 55 µs，
  `b4_undo_cycle` 真 undo→redo 3 轮、每事务 6–8 ms；薄插件原型 `PLUGIN_PROBE_PASS`；
  上手回放 `tools/onboarding-check.py` 18 PASS / 1 WARN / 约 8 s。
- 真模型验收：`llm_e2e.py` 九条 9/9；`llm_bigscene.py` 400 兄弟 + 12 层深链 3/3。
- 引擎内 LLM 循环（`agent.llm.*` + 停靠面板）真机跑通。
- **视觉闭环真机跑通**：截图工具的 base64 转成 `image_url` 内容块发给模型；
  P3 又补了 4 固定视角（top/front/right/back，截完恢复相机）、`save_to` 落 PNG、
  `vision_mode=auto|always|never` 与每步图片预算。`llm_vision.py` 14/14
  （4 视角非空且互异、PNG 头正确、相机恢复、auto 有图、never 为 0）。
- **二进制旁路已接**：`blob=true` 时大截图/大文件换成 `__bin__` + 后续二进制帧；
  M4/T3 真机验过。
- **script 工具链补全**：`script.check` / `script.create` / `script.patch` /
  `script.test_run` 五个工具；真机 `--tests script` 106/106，覆盖确认门、
  唯一匹配、write-then-run 的缓存失效（`CACHE_MODE_IGNORE` 重载）与只 parse
  不执行的检查边界。
- **P9 粒度补齐**：`editor_ui.menu.run` / `control.list` / `control.select`、
  animation `clip.create` / `track.add` / `keyframe.list|set|remove`、
  `audio.layout.save|load`、`script.check` 共 11 个工具；动画写操作走 before/after
  原子替换并返回顶层 `undo_seq`，材质支持 `next_pass.albedo_color` 点号深层路径。
- **P11 资源闭环**：`resource.load`（路径 → 句柄，同路径复用，`HandleTable::adopt_ref`
  保活 `ResourceLoader` 弱引用缓存）与 `resource.save`（句柄 → `ResourceSaver::save`，
  确认门 + `dry_run` + `overwrite` 冲突码）；真机 P5 资源组 I1–I12（含 dry_run 与 overwrite 分支）全过，`p5` 288/0。
- **P12 资源创建/释放**：`resource.create`（只造 Resource 子类，`dry_run` 不创建，
  `acquire_owned` 接管）与 `resource.release`（`HandleTable::release_lease` 单句柄租约；
  最后一份回收游离资源并留墓碑）；真机 P5 J1–J10 全过，`p5` 298/0。
- **P13 场景身份/信号生命周期**：`scene.node.rename`（非法字符 `-32602` + `sanitized` 建议）、
  `scene.node.duplicate`（整棵子树，保留信号/组/脚本/嵌套场景实例，owner 映射）与
  `scene.signal.disconnect`（原 flags 读回、undo 按原 flags 重连）；三工具全走 UndoRedo。
  真机 P5 K1–K28 全过，`p5` 326/0；T3 138/0、P1 96/0、game 79/0。
- **P14 场景扩展**：`scene.node.group.add` / `remove`（persistent 原值恢复）、
  `scene.instantiate`（`PackedScene::GEN_EDIT_STATE_INSTANCE`，保留嵌套场景，owner 映射）、
  `scene.signal.emit`（按 `get_signal_list()` 收敛参数，确认门；无监听者也算成功、
  `emitted=false` / `listeners=0`）、`scene.save`（另存为需 `overwrite=true` 才覆盖）、
  `scene.new`（只开空标签）。P5 L1–L38 全过，`p5` 366/0；T3 138/0、P1 96/0、game 79/0。
  资源实例级属性读写已存在（`resource.get` / `resource.set`），本轮只修了 §7.58 的过时说法，
  没有重复造工具；`engine.classdb.create` 的 `properties` 仍是属性包，不是原生构造参数
  （ClassDB 原生类没有可变构造函数）；`scene.node.call` 不单独做，用 full 档
  `engine.classdb.call`，避免把任意方法调用下放到日常档；`scene.open` 的唯一入口仍是
  `editor.scene.open`。
- `dist/` 已用 `tools/package.py --engine D:\godot-master\godot-master --force` 按 P14
  重新打包（二进制 146.1 MB，VERSION 记 `ddc47d3`，sha256 前 16 位
  `a20ea0bad5df6bce`）；`tools/package.py --check` 八项全绿。
- 已提交 `2be8e48`（P9/P10 主体）、`e2d9a97`（script.check 编译阶段）、`5429040`（P11 资源 load/save）、
  `c18bacf`（P12 资源 create/release）、`56c553f`（P13 场景身份三工具）与
  `ddc47d3`（P14 场景扩展 + `tools/self-dev.py`）；
  `main` 一支，仓库没配 remote、未 push。

**P7 也已落地**：单测 / 基准 / 薄插件原型 / 上手流程（见 §4）；
**P8 已落地**：`editor.redo` 真回归、b1 空闲 max 窗口化归因、P5 四类域深度、
`editor.run.scene` 真起停与 `engine.quit` 真退出码（lifecycle 20/0）。
**P9 已落地**：UI 菜单/控件级操作、动画关键帧、音频布局落盘/加载、GDScript
检查；真机 `--tests p5` 326/0、UI 122/0、script 106/0、game 77/0、T3 138/0，
危险档 95 / full 97 工具，只读档 31 / 写档 83。
**P11 已落地**：`resource.load` / `resource.save`；P5 288/0，T3 138/0，P1 96/0，game 78/0。
**P12 已落地**：`resource.create` / `resource.release`；P5 298/0（P13 后 326/0），T3 138/0，P1 96/0，game 79/0。
**P13 已落地**：`scene.node.rename` / `scene.node.duplicate` / `scene.signal.disconnect`
（提交 `56c553f`）；P5 326/0，T3 138/0，P1 96/0，game 79/0；工具面 108 个 / 296 参数。
**P14 已落地**：`scene.node.group.add/remove` / `scene.instantiate` / `scene.signal.emit` /
`scene.save` / `scene.new`；P5 366/0，T3 138/0，P1 96/0，game 79/0；工具面 114 个 / 310 参数；
`tools/self-dev.py` 提供自开发闸门与离线 bundle（GitHub 远端仍未配置，见 §3）。
**真人盲测包已就绪**（`examples/blind-test-kit/`，可打成 `dist/blind-test-kit-*.zip`），
但**真人结果尚未执行**，需要外部参与者（方法写在 `docs/20` §6，未伪造结果）。
P6 的 MCP SSE/事件/resources 均已落地（见 §4）。

### 0.1 开发到哪了（2026-11-24 快照；2026-11-30 补 P9）

按 `docs/18` §7 的排序，第 1、2 条已完成，另外补掉两个散落缺口：

| docs/18 §7 | 状态 |
|---|---|
| ① 运行时闭环（冻结时钟 / 注入命名 action / 读运行时状态） | ✅ 提交 `1bc0699`（runtime 五个工具） |
| ② 快赢三件：`tools.batch` / `script.test_run` / `logs.read`+`logs.list` | ✅ 本次提交 |
| ④ 域宽度（script + P5 四类 + P9 粒度） | ✅ 2026-11-30（`script.create` / `script.patch` / `script.check`）；P5 最小闭环后又补深度：animation 6→11（关键帧编辑）、audio 7→9（layout 落盘/加载）、tilemap/gridmap 批量、material 点号深层路径、播放状态撤销、材质/音频落盘选项，真机 `--tests p5` 326/0 |
| — 补：`scene.node.set` 的 OBJECT 属性赋值（docs/16 §7.58） | ✅ 本次提交（G11 从缺口探针转为 22 条正例） |
| — 补：游戏运行模式必然崩溃（`EditorNode` 裸解引用） | ✅ 提交 `e848893`，并有常驻回归 `--tests game` |
| — 补：P4 运行时步进 / 句柄属性 / `classdb.create` 属性包 | ✅ `runtime.step`（帧门控 async）、`resource.get/set`、`engine.classdb.create { properties? }`；当时 P1 96/0、runtime 64/0、game 62/0（game 现已 77/0） |

**下一步从这里接**（P0–P7 已完成；以下只剩已知边界，不是未开工）：

1. **③ 视觉**：✅ P3 完成。单视角→4 固定视角、`save_to`、`vision_mode` 路由与预算；
   真机 `llm_vision.py` 14/14。仍缺 hi-godot 的 `game` / `cinematic` 视角。
2. **④ 域宽度**：✅ P5 完成并加深（animation 11 / tilemap+gridmap 6 / audio 9 / material 3，
   `--tests p5` 326/0）；P9 补了动画关键帧、音频 layout 落盘/加载与材质点号深层路径；
   播放状态已进 UndoRedo（无撤销栈时降级），material 的 `save=true`、audio layout 的
   `set_default=true` 都能真正落盘。
3. **⑤ 薄插件原型**：✅ P7 完成（`examples/plugin-prototype`，`PLUGIN_PROBE_PASS`）；
   结论与替代不了的边界见 `docs/19`。
4. **P6 MCP**：✅ 已完成。stdio + SSE、事件转发、`resources/list|read`；`cargo test -p agenthost-mcp` 55 条（含 SSE 端到端与 resources 沙箱）。
5. **P7 工程化**：✅ 单测 23 / `b1_idle` + `b4_undo_cycle` / 插件原型 / `onboarding-check.py`
   18 PASS + 1 WARN。**真人盲测未做**，需要用户安排外部参与者，方法见 `docs/20` §6。
6. **P8/P9 边界**：✅ `editor.redo`；✅ b1 max 55 µs；✅ P5 深度；✅ `--tests lifecycle`
   （run.scene 真起停 + quit 退出码 7）；✅ P9 UI 菜单/控件、动画关键帧、音频
   layout 落盘/加载、`script.check`；✅ 真人盲测包（独立工程 + `rpc.py` +
   `verify.py` + 评分表，模拟 transcript 端到端自测 7/7）。剩余：**真人盲测未执行**
   （需要外部参与者）；material 按 path 写入不落盘，动画播放状态不进撤销栈。

### 0.2 这台验证机的工具链（2026-11-29，路径以 §1 为准）

| 东西 | 路径 |
|---|---|
| 引擎源码树 | `D:\godot-master\godot-master`（4.8 beta，`version.py` major 4 minor 8；无 `.git`，有 `bin`） |
| 模块挂载 | `D:\godot-master\godot-master\modules\agenthost` → 本仓库 `engine\modules\agenthost`（junction） |
| 引擎产物 | `D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.exe`（及 `.console.exe`） |
| 工具链 | VS BuildTools `D:\Dev\VSBuildTools`（MSVC 14.44）/ Python `D:\Dev\Python315` / SCons 4.11.1（`pip --isolated install --target %TEMP%\scons_pkg`） |
| 构建命令 | `PYTHONPATH=%TEMP%\scons_pkg python -c "import sys; from SCons.Script import main; sys.exit(main())" platform=windows target=editor accesskit=no d3d12=no -j6`（在源码树根） |
| LLM 网关 | `http://127.0.0.1:3425/v1/chat/completions`，模型 `auto/deepseek-v4.1-flash`，key 任意（本机回环） |

**补丁 0002 已应用在这棵源码树上**（不应用则 `runtime_tools.cpp` 编译不过）；换一棵源码树
先按 `engine/patches/` 打 0001/0002。构建产物与对象文件留在源码树里，未清理——它本来就是
一次性的验证树。这台机器上 `-j14` 会随机出现无输出的 `Error 1`（疑似内存压力），`-j6` 稳定。

---

## 1. 环境：这台机器上唯一正确的路径

| 东西 | 在哪 | 说明 |
|---|---|---|
| 本仓库（git） | `E:\GitHub\我的项目\godot-agent-main` | 我们写的全部东西在这里；`main`、无 remote |
| 引擎源码 + 构建树 | `D:\godot-master\godot-master` | Godot 4.8 beta（无 `.git`），**只读**，不要在里面写我们的代码 |
| 模块挂载 | `D:\godot-master\godot-master\modules\agenthost` → `E:\GitHub\我的项目\godot-agent-main\engine\modules\agenthost` | **Junction**：改本仓库的文件立刻在构建树可见，不需要拷贝 |
| 构建产物 | `D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.exe`（+ `.console.exe`） | 测试用 `.console.exe`（日志进标准输出，出问题看得见） |
| 分发包 | `E:\GitHub\我的项目\godot-agent-main\dist\`（gitignore） | `tools/package.py` 产出 |

**这台机器上 `engine/godot/` 并不存在**：`README.md` 里"挂成 `engine\godot`"写的是通用做法，
我们实际用的是**反向挂载**——把我们的模块 Junction 进上游构建树（上一行那一条）。
所以：`engine/godot/` 下没有源码是对的，不要为此刻意建一个；
要在上游源码里找东西，直接去 `D:\godot-master\godot-master`（`docs/09` 里的行号引用都是相对它）。

改代码的**唯一**方式是在 `E:\GitHub\我的项目\godot-agent-main` 下改；
`D:\godot-master\godot-master\modules\agenthost` 里看到的同一批文件是同一个文件，
不要以为有两份。

---

## 2. 构建与验证（照抄这几条）

```powershell
# 收尸：链接/端口都会被残留进程占住，症状伪装成"引擎起不来"
Get-Process godot.windows.editor* -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Seconds 2

# 构建（增量约 30 秒 ~ 2 分钟）。accesskit/d3d12 必须关；不要加 dev_build=yes
Set-Location 'D:\godot-master\godot-master'
$env:PYTHONIOENCODING='utf-8'
$env:PYTHONPATH="$env:TEMP\scons_pkg"
& D:\Dev\Python315\python.exe -c "import sys; from SCons.Script import main; sys.exit(main())" `
  platform=windows target=editor accesskit=no d3d12=no -j6

# 单 TU 编译检查（改完一个 .cpp 先跑它，比整体构建快得多）
pwsh -File "$env:TEMP\tu.ps1" -File 'E:\GitHub\我的项目\godot-agent-main\engine\modules\agenthost\<改的文件>'

# 真机集成测试（all = m1+m3+ui+m4，不含 t3；t3 隐含 --agent-allow-danger）
Set-Location 'E:\GitHub\我的项目\godot-agent-main\tests\integration'
$exe = 'D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe'
python run_engine.py --tests all --agent-write --exe $exe
python run_engine.py --tests t3 --exe $exe

# 纯 Python 单测（不启动引擎，秒级）
python ..\unit\run.py

# 上手流程回放（起真引擎，按 demo-project README 跑三条任务）
python ..\..\tools\onboarding-check.py --exe $exe --port 4341

# 客户端自检（不需要引擎）
python run_all.py --self-test-only

# 提交前机械检查（几秒，不需要引擎）
Set-Location 'E:\GitHub\我的项目\godot-agent-main'
python tools/pre-commit.py

# 自开发闸门（agent 改完自身代码：目录/生成物/单测/集成自检/cargo test）
python tools/self-dev.py check
python tools/self-dev.py rust       # Rust 红了只看这一条
python tools/self-dev.py bundle     # 离线 git bundle 到 dist/
```

**`dev_build=yes` 是个陷阱**：加了之后产物改名成 `godot.windows.editor.dev.x86_64.exe`，
与 `dist/`、与所有脚本里写死的路径都不一致，而且会触发一次近六分钟的全量重编。

三校验（改 specs 或工具后必跑）：`tools/check-layout.py`、`tools/gen-protocol.py --check`、
`tools/gen-schema.py --check`（114 工具 / 310 参数）。控制面：`cd control-plane; cargo test --workspace --offline`。

---

## 3. 已验证的数字（真机跑出来的，别凭印象引用）

| 项目 | 数字 |
|---|---|
| 工具规格 | 114 个工具 / 310 个参数（scene 28/80、resource 16/35、editor_ui 28/68、runtime 6/9、logs 2/3、script 5/12、animation 11/43、tilemap+gridmap 6/29、audio 9/17、material 3/14） |
| 分层 | T1 44 / T2 57 / T3 13 |
| 启动档可见数 | 只读 **7 能力位 / 33 工具**；写档 **16 / 96**；危险档 **24 / 108**；full 档编辑器内 **110**（runtime 控制/注入/步进 4 个不出现）；游戏进程只读 **25** / 写档 **49** |
| 集成测试 | M1 331 / M3 143 / UI 122 / T3 138（1 已知 WARN）/ P1 96 / M4 79 / game 79 / runtime 64 / batch 81 / logs 39（1 WARN）/ script 106（1 WARN）/ P5 366 / lifecycle 20 / onboarding 18（1 WARN） |
| 单测 / 基准 / 上手 | `tests/unit` 23/0；b1 空闲 p50 1 / p95 3 / max 55 µs；b4 真 undo→redo 3 轮、事务 6–8 ms；`onboarding-check.py` 18 PASS / 1 WARN / 约 8 s；plugin `PLUGIN_PROBE_PASS` |
| 目录规则 | 53 条登记 / 53 目录 / error 0（4 个文件超 1500 行是已知 WARN） |
| 坑清单 | `docs/16-gotchas.md` §7.1 – §7.75（76 条，每条都真实发生过） |
| 二进制 | 构建于 2026-11-30 16:03:17（P14），sha256 前 16 位 `a20ea0bad5df6bce` |

写进代码的断言与这些数字绑定（`control-plane/crates/schema/src/lib.rs` 的
`tool_count_is_114` / `param_count_is_stable` / `tier_counts_are_stable`）。
**加工具必须同时改这三处断言 + `gen-schema.py` 重生成 + `test_t3.py` 的常量**，
否则 `cargo test` 与 T3 会红——这是故意的，数字变了应该在 diff 里被看见。

---

## 4. 下一步：按优先级

### 4.1 危险工具族（已完成）

下表六个缺口已在 2026-11-30 全部落地（`fs.delete`、`engine.settings.set`、
`editor.run.scene`、`engine.quit`、`engine.script.eval`、`engine.classdb.call/set`），
`engine.classdb.call` / `set` 只在 full 档。历史清单保留在这里是为了记住
"能力位先于工具"的顺序：先声明策略上限，再补实现，最后把真机 `tools.list` 当判据。

| 能力位 | 已落地工具 | 风险 |
|---|---|---|
| `fs.write` | `fs.delete` | 删文件，不进 undo |
| `engine.settings.write` | `engine.settings.set` | 改 ProjectSettings |
| `editor.run` | `editor.run.scene` | 起停游戏 |
| `engine.control` | `engine.quit` | 退出引擎 |
| `engine.script` | `engine.script.eval` | 执行任意 GDScript，**不可撤销** |
| `engine.reflect.call` / `.write` | `engine.classdb.call` / `.set` | 反射调任意方法，**绕开全部保证**（仅 full 档） |

新增危险工具仍必须照 `docs/07 §6` 的确认门写法（工具只读 `p_ctx.confirmed`，
回 `-32012` 必须带 `data.confirm_request`，**绝不自己造令牌**——那是 `docs/16 §7.55` 的死锁）。

加一个工具的完整清单（照 `engine/modules/agenthost/tools/builtin/resource/README.md` 与 `AGENTS.md §4`）：
实现函数 → `ParamSpec` 数组 → 表行 → `specs/tools/*.toml` → `gen-schema.py` 重生成 →
`lib.rs` 三处断言 → `test_t3.py` 常量（若进危险档）→ 真机验证 → 回归。

### 4.2 二进制旁路 `__bin__`（已接）

**先分清两件不同的事**，它们常被混成一件：

| 场景 | 数据要不要出进程 | 缺的是什么 |
|---|---|---|
| **外部客户端**（Rust 控制面 / Python 测试 / MCP）调 `render.screenshot` | 要，走 WebSocket | ✅ 已接：`blob=true` 时大图走 `__bin__` + 二进制帧，默认仍 base64 |
| **引擎内 LLM 循环**（面板里那个 agent 自己看图） | **不出去**，图直接进 HTTP 请求 | ✅ 已实现（2026-11-29）：多模态消息构造；P3 加 4 视角 + vision 路由 |

用户直觉是对的：**前端（引擎内）操作根本不需要二进制旁路**。引擎内 agent 要"看图"，
只需要把 PNG 字节拼成 OpenAI 兼容的 `image_url` 内容块发给自己调的模型；
走不走 WebSocket 二进制帧与它无关。2026-11-29 已按这个顺序落地 ①②：

- `tool_result_to_content`（`dispatch/llm_protocol.cpp`）先拆 `tools.call` 的回包信封
  （`cr.value` 是 `{ok,result,undo_seq,ms,dry_run}`，之前又包一层，模型看到的是
  `result.result.*`，截图检测永远摸不到 base64——这是视觉缺口的真正根因）；
- 按类型分流：文本仍截 6000 字符；截图（`base64`+`width`+`height`）摘掉 base64，
  作为下一条 **user** 消息的 `image_url` 内容块（OpenAI 的 `role=tool` 只收文本，
  图片塞 tool 里是兼容实现私约），模型看过即从历史移除；
- `agent.llm.state.images_sent` 是"图真的进了请求体"的独立判据；
- 真机 `tests/integration/llm_vision.py` 4/4：模型答出只在像素里的"橙色球"，
  `images_sent=1`、1 步完成。
- P3 扩展：`render.screenshot` 的 `view=top/front/right/back` 用编辑器轨道相机
  （`Node3DEditorViewport::get_state/set_state`）临时换视角，`RenderingServer::draw`
  同步画一帧后取图，再把相机写回并核对；`save_to` 走 `res://`/`user://` 写 PNG。
  `vision_mode=auto|always|never` + `max_images_per_step` 控制图片块；`never` 时
  截图工具仍成功但 `images_sent=0`。真机 14/14。

③ 二进制旁路 ✅ 已接（opt-in，只为外部客户端省 33% 传输），现状见下。

外部客户端侧的现状（全部核实过）：

- **规格**：`specs/protocol.toml` 的 `[binary]` 写死 17 字节固定头
  （`u8:kind` / `u64:stream_id` / `u32:total_len` / `u32:chunk_offset`，大端）、四种 kind、
  `reference_field = "__bin__"`、`kBinaryThreshold = 65536`。`tools.call` 的请求参数表已登记
  `blob`，`docs/05 §8` 的"未接"注已改成"已接"。
- **服务端**：`io/ws_server` 的 `OutMsg` 有 `Binary` kind，`send_binary()` 按 64 KiB 切片，
  首片 0x01、中间 0x02、末尾空 0x03；`dispatcher_tools_call.cpp` 在 `blob=true` 时把
  `base64`（截图）或 `content` + `encoding=base64`（`fs.read`）超过阈值的部分替换成
  `__bin__` / `bytes`，JSON 先发、二进制后发。
- **工具侧**：两个截图工具不再放恒空 `__bin__` 占位，只回 base64；由 dispatcher 统一决定
  是否走旁路，避免"工具承诺了、传输层没接"的两套真相。
- **客户端**：Rust `client.rs` 有 `take_binary_stream` / `read_binary_stream`（17 字节头大端、
  乱序/缺口/短结束都报错）；Python `tests/integration/ws_client.py` 有 `read_binary`。
- **验证**：M4 79 条（B1–B8 二进制组）、T3 138 条（H1–H4）真机通过；Rust 侧
  2 个聚合单测 + 1 个假服务端集成测试。

### 4.3 已知缺口（冻结成断言，是缺口不是 bug）

1. 没有工具接受资源句柄做实例级属性读写（`resource.info` 只收 path）。
2. `engine.classdb.create` v1 不接受构造参数。

`scene.node.set` 那条（OBJECT 属性值）**已经补上**：整数句柄经 `HandleTable` 解析，
`PROPERTY_HINT_RESOURCE_TYPE` 逐个 `is_class()` 校验，`null`/`0` 清空，不兼容回 `-32602`
并带 `property`/`expected`/`got`（`docs/16 §7.58` 已标为已修复，T3 的 G11 组现在是正例）。

### 4.0 竞品调研的结论（读 `docs/18-competitive-analysis.md`）

**别再说"没有竞品"。** 调研发现两个方向完全一致的小项目在位：Solers（Godot fork +
引擎内 agent，38★，仍是架构文档阶段）与 GDLLM（in-editor harness，40★）。它们的规模
都很小、都不构成威胁，但"我们是唯一做这件事的"这句话已经不成立，别写进任何文档。

结论分三段：

1. **机制维度我们领先，而且是插件形态拿不到的**：真 `UndoRedo` 栈、权限三层（启动档 ∩
   会话档 ∩ 工具内）、`dry_run` 预演、确认门、生成式契约、句柄生命周期。前四项要求
   "拥有事务边界与进程级开关"，GDScript 插件只能包一层。
2. **三处仍未收口，但已不是“全无”**：
   - **运行时自证**：`runtime.*` 六个工具 + `runtime.step` 帧门控异步步进已落地，
     真机 `--tests runtime` 64 条；`editor.run.scene` 真起停与 `engine.quit` 真退出码
     已在 `--tests lifecycle` 20/0 验证。
   - **视觉**：✅ P3 已补 4 固定视角、`save_to`、`vision_mode` 路由与每步图片预算。
   - **域宽度**：114 vs hi-godot 120+ ops / tug 157；script 四件与 P5 深度已补：
     animation stop/queue/blend、tilemap/gridmap 批量、audio 建删 bus + 效果器链、
     material 贴图路径。仍缺更细的动画曲线编辑、audio 布局落盘（刻意不碰文件）、
     任意深层子资源属性路径。
3. **快赢三件已经做完**（对标 hi-godot）：`tools.batch`（原子回滚，批处理）、
   `script.test_run`（跑 GDScript 套件）、`logs.list` / `logs.read`（日志分源）。
   —— 这三件落地后工具面从 44 涨到 55；script.create / patch 再补到 57，P1 后到 64，见 §3。

**开放问题（未验证，别当结论用）**：Solers 的设计原则第 7 条说"能用插件验证的，不急着
深 fork"。我们的深 fork 选择还没被证明更优——只证明了"拿到了插件拿不到的几件事"，
代价是 rebase 与分发（需自建二进制、上不了 AssetLib）。要收口这件事需要写一个最小插件
原型量差多少，**目前没做**。

### 4.4 交付门面

`examples/demo-project`（三条新手任务，回包是照抄实测）+ `tools/pre-commit.py` + CI 已落地。
剩下的是**陌生人盲测**：找一个没看过这个仓库的人，只给 `README.md`，看能不能在
30 分钟内跑通示例——这一步只能真人做。

---

## 5. 陷阱速查（会重复踩的）

完整 76 条在 `docs/16-gotchas.md`。最近几条最容易再犯：

| 条目 | 一句话 |
|---|---|
| §7.55 | 工具**不得自造确认令牌**：dispatcher 会 `args.erase("confirm")`，工具读 `args["confirm"]` 恒空 → 覆盖写/批量删 100% 死锁 |
| §7.56 | `dry_run` / `confirm` / `timeout_ms` 是**信封层**参数，塞进 `args` 一律 `-32602` |
| §7.52 | `.tscn` 的 `parent` 是**相对场景根**的路径，写父节点名不报错但会把节点挂错层 |
| §7.53 | `scene.tree.get` 的 filter：起点自身也参与匹配，`name_contains` 大小写不敏感 |
| §7.54 | `scene.node.get` 默认只回**非默认值**，要读 (0,0,0) 必须 `include_defaults: true` |
| §7.57 | `ClassDB::instantiate` 出的 RefCounted 带初始引用，只记号不接管 = 永久泄漏 |
| §7.48 | `get_file_import_is_valid()` 对 `.tscn`/`.log` 也返回 true，判"可导入"用 `ResourceFormatImporter::get_importer_by_file()` |

环境类注意：

- 探针/脚本里 `rpc.call()` **已经 unwrap**，返回的就是 `{ok,result,...}` 信封，别再取 `["result"]["result"]`。
- 起引擎**不要** `stdout=PIPE`（启动日志超过 64 KB 管道缓冲会把引擎阻塞在写调用上，
  表现成"端口起不来"）；写文件。
- `--quit-after 600` 在 headless 下只有约 4 秒（帧率被 `low_processor_mode_sleep_usec` 限到 ~145 fps），
  要用 3000。
- 只有引擎**正常退出**才会走析构发 `engine.shutting_down`；`taskkill` 测不到。
- `async && !dry_run` 的工具会回 `task_id`；`task.*` 事件由 `event/TaskQueue` 产生，
  现在有两个生产者（`resource.reimport` 的 `async=true` 与 `resource.reimport_all`）。

---

## 6. 不要做的事

- 不要改 `D:\godot-master\godot-master` 里的上游文件（除 `engine/patches/` 里已登记的中文界面补丁）。
- 不要在仓库里写 `*.log`（构建日志写 `%TEMP%`，`check-layout.py` 会 error）。
- 不要为让检查变绿而放宽检查（放宽过一次，下一个坑就抓不到了）。
- 不要在 `tools/builtin/` 下**直接**加第 17 个文件：直接子项已经顶到 `specs/layout.toml`
  给该条目的 `max_width = 16` 上限，新工具请按概念下沉子目录（先例：`tools/builtin/resource/`、
  `tools/builtin/input/`、`tools/builtin/logs/`、`tools/builtin/script/`），
  并在 `SCsub` 里显式加一行（它不是递归 glob）。
- 中文一律写 `String::utf8("...")`；裸中文字面量会被 `String(const char*)` 按 Latin-1 解码成乱码。
