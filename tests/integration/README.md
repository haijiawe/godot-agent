<!--
dir
purpose: 端到端：真起引擎、真说话、真改场景再撤销
owner: root
layer: 5
depends: [engine, control-plane]
forbidden: []
-->
# tests/integration/ — 端到端测试

真起一个引擎进程，真连 WebSocket，真调工具。这一层是**唯一**能证明"agent 真的能操作引擎"的东西；
单测证明的是"逻辑对"，不是"能跑"。

## 文件

| 文件 | 作用 |
|---|---|
| `ws_client.py` | 最小 WebSocket 客户端（RFC 6455，纯标准库）+ JSON-RPC 2.0 封装 + 契约型假服务端 `FakeServer`。 |
| `test_m1.py` | M1 契约断言（只读面）。一套断言**两种跑法**：真引擎 / `--self-test` 连假服务端。 |
| `m3_helpers.py` | M3 的共享件：断言器 `Checker`、假服务端 `M3Handler`（按 specs 实现 20 个工具）、工具元数据表。**不含断言**。 |
| `test_m3.py` | M3 契约断言（写操作 + 撤销 + dry_run + 路径 + undo_seq）。同样两种跑法。 |
| `ui_helpers.py` | UI 的共享件：`UIHandler`（继承 `M3Handler`，补 19 个 `editor_ui.*` 工具与可变界面状态）+ 12 个可注入缺陷 + `UiSession` 读回助手。**不含断言**。 |
| `test_ui.py` | UI 契约断言（可见性 / dry_run 语义 / applied / 相机缩放 / 选中 / 主屏幕 / 命令 / 错误自纠）。同样两种跑法。 |
| `test_t3.py` | T3 契约断言（危险档可见性 / 风险分级 / 确认门签字 / 输入注入 dry_run / 错误路径 / 反射实例化）。同样两种跑法，但真引擎要 `--agent-allow-danger` 启动。 |
| `test_game_mode.py` | **游戏模式**断言（不带 `--editor`）：进程不崩、`mode="game"`、`editor.*` 能力位工具全隐藏、后端工具可用、确认门照旧成立。真引擎必须**不带** `--editor`，见 `--tests game`。 |
| `test_runtime.py` | **运行时闭环**断言（游戏模式 + 危险档）：冻结时钟后 `elapsed` 停而 `frame_count` 继续涨、注入动作后 `press_count` 增长、`release` 后停、编辑器进程里控制/注入类不可见。用专用夹具 `tests/fixtures_runtime/`，见 `--tests runtime`。 |
| `test_batch.py` | `tools.batch` 断言（fail-fast 停在下标、原子回滚走撤销栈、`undo=false` 的工具让整次回滚被否决、批内元素没有 `confirm` 键）。两种跑法，见 `--tests batch`。 |
| `test_logs.py` | `logs.list` / `logs.read` 断言（两个来源写死、文件不存在不是错误也不创建、`total_lines` 是文件总行数、`level` 是文本匹配）。两种跑法，见 `--tests logs`。 |
| `test_script.py` | `script.create` / `script.patch` / `script.test_run` 断言（覆盖确认门、唯一匹配、dry_run 不落盘、write-then-run 看见新内容、越界回 `-32602`、三相位失败回 `-32011` 带 `phase`、日志捕获与截断）。真引擎侧还会另起一台验失败路径，见 `--tests script`。 |
| `test_onboarding.py` | 按 `examples/demo-project/README` 回放三条新手任务（读树 / dry_run+真改+回读 / 建节点+撤销+信封保护）；headless 截图预期失败记 WARN。见 `--tests onboarding`。 |
| `run_engine.py` | 预检（清残留 + 端口 + 文件锁）→ 起引擎 → 等端口 → 跑测试 → 收尸（杀整棵进程树并轮询确认）。 |
| `llm_bigscene.py` | **大场景真模型验收**：造 400 兄弟节点 + 12 层深链，压上下文与深度上限。需要 API key，不进 `run_all.py` |
| `llm_e2e.py` | **真 LLM 端到端**：把 108 个工具交给真模型，让它自己决定调什么，再由脚本走 RPC 独立核对结果。需要 API key 与网络，不进 `run_all.py`。 |
| `llm_vision.py` | **引擎内视觉闭环**：让引擎内循环自己 `render.screenshot`，验截图有没有作为 `image_url` 进请求体、模型能不能答出只在像素里的信息。必须开窗口（headless 没渲染），不进 `run_all.py`。 |
| `run_all.py` | 总入口：**二十步**——十条自测（M1/M3/UI/T3/M4/game/runtime/batch/logs/script）+ 十台真引擎（同一顺序）。端口按 `--port +0/M1、+1/M4、+2/game、+3/runtime、+4/M3、+5/UI、+6/T3、+7/batch、+8/logs、+9/script` 分配，每步一台新引擎。 |
| `README.md` | 本文件。 |

拆 `m3_helpers.py` 的原因不是洁癖：`docs/10-directory-rules.md` 规定单文件 ≤1500 行，
而"假服务端 + 20 个工具的契约元数据 + 断言器"本身就 1100 多行。断言留在 `test_m3.py`，
这样"测试改了什么"和"模拟器改了什么"在 diff 里是两件事。

`ui_helpers.py` 是同一条理由的延续，并且是**继承**而不是复制：`M3Handler` 已经实现了
握手、`tools.list`、`tools.call` 分发、句柄解析、`scene.*` 全套假工具与 `_err` 形状，
`UIHandler` 只覆盖三处（`_visible` / `_tool_entry` / `_tools_call` 换成"20 + 19 = 39"的合并表）
再加 19 个 `_tool_editor_ui_*` 方法。`Checker` 直接 `from m3_helpers import`，全仓库只有一个。

## 怎么跑

```powershell
# 1. 不需要引擎、不需要编译：同一套断言连假服务端 + 负向对照（唯一的无引擎证据）
python tests\integration\test_m1.py --self-test
python tests\integration\test_m3.py --self-test
python tests\integration\test_ui.py --self-test
python tests\integration\test_t3.py --self-test
python tests\integration\test_batch.py --self-test
python tests\integration\test_logs.py --self-test
python tests\integration\test_script.py --self-test
python tests\integration\test_p5_domains.py --self-test

# 2. 只做预检：清残留进程、查端口、查 exe 是否被锁（构建前跑这个最安全）
python tests\integration\run_engine.py --check-only

# 3. 真引擎（需要先编出带 agenthost 模块的编辑器）
$env:GODOT_EXE = '<引擎目录>\bin\godot.windows.editor.x86_64.console.exe'
python tests\integration\run_engine.py --port 4141                      # 只读档 M1
python tests\integration\run_engine.py --port 4141 --agent-write --tests m3   # 写档 M3
python tests\integration\run_engine.py --port 4141 --agent-write --tests ui   # 写档 UI
python tests\integration\run_engine.py --port 4141 --tests t3                # 危险档 T3（自动带 --agent-allow-danger）
python tests\integration\run_engine.py --port 4141 --agent-write --tests game  # 游戏模式（不带 --editor）
python tests\integration\run_engine.py --port 4141 --tests runtime             # 运行时闭环（游戏模式 + 危险档，自动带 --agent-allow-danger）
python tests\integration\run_engine.py --port 4141 --tests batch                # 批处理（自动带 --agent-write）
python tests\integration\run_engine.py --port 4141 --tests logs                 # 日志读取（只读档即可）
python tests\integration\run_engine.py --port 4141 --tests script               # 引擎内跑 GDScript（自动带 --agent-allow-danger）
python tests\integration\run_engine.py --port 4141 --tests p5                   # 域宽度：animation/tilemap/gridmap/audio/material（自动写档 + p5.tscn）
python tests\integration\run_engine.py --port 4141 --tests lifecycle            # editor.run.scene 真起停 + engine.quit 真退出码（危险档）
python tests\integration\run_engine.py --port 4141 --tests onboarding           # 按 demo-project README 回放三条新手任务（自动切工程 + 写档）

# 4. 一步到底
python tests\integration\run_all.py --strict
```

UI 那套**必须**带 `--agent-write`：`editor_ui` 的写工具（`snap.set` / `tool_mode.set` /
`main_screen.switch` / `viewport.*` / `command.run`）要 `editor.ui.write`，只读档里它们
根本不出现，A 组会直接红在"19 个工具全可见"上。

`--tests t3` **必须**是危险档：七个 T3 工具（`control.press` + `dialog.accept` +
四个 `viewport.*` 注入 + `engine.classdb.create`）要 `editor.ui.input` / `editor.ui.dialog` /
`engine.reflect.create`，写档里也不出现。`run_engine.py` 见 `--tests t3`
就自动追加 `--agent-allow-danger`（该参数隐含写入档，24 个能力位 / 102 个工具），
不要另外再加 `--agent-write`。

`--tests batch` 自动追加 `--agent-write`（回滚靠撤销栈，批里的写工具得先能生效）；
`--tests logs` 什么都不加，只读档就够（前提是引擎开着文件日志，PC 默认开）；
`--tests script` 自动追加 `--agent-allow-danger`（`engine.script` 只在危险档授予）。

**`all` 不含 `t3`**，这是有意的：`--tests all` 用同一个引擎进程跑 M1/M3/UI，而 T3 需要不同
启动档；混进去只会让"降档失效"这类回归被掩盖（两个档的工具表本来就不同）。

**`all` 也不含 `game`**，同样是启动档的理由：它要**不带** `--editor` 起一个真游戏进程。
一条测试命令的覆盖面就是它能证明的全部——2026-11-18 之前 `run_engine.py` 只有编辑器那条命令，
于是"模块在游戏进程里必然崩"活了很久没人发现。`--tests game` 就是补上缺的那条命令。

**`all` 也不含 `runtime`**，理由同上（游戏模式 + 危险档 + 专用夹具三项都和 `all` 不同）。

**`all` 同样不含 `batch` / `logs` / `script` / `p1` / `p5`**：它们要的启动档各不相同（batch 写档、logs 只读、
script 危险档、p1 full 档、p5 写档 + 专用场景），混进 `all` 就得给同一个引擎进程改档。要一次跑全，用 `run_all.py` 加
手动补一条 `--tests p1`。

### 现在各套多少条（真引擎实测）

| 套件 | 通过 | 警告 | 启动档 |
|---|---|---|---|
| M1 | 331 | 0 | 只读 |
| M3 | 143 | 0 | 写档 |
| UI | 122 | 0 | 写档 |
| T3 | 138 | 1 | 危险档；含 H 组二进制旁路；WARN 是 headless 无 gizmo，`D13 gizmo_drag` 验不了 |
| P1 | 96 | 0 | full 档（`--agent-allow-all`；`engine.classdb.call/set` 只在 full 档可见） |
| M4 | 79 | 0 | 写档；含 G 组二进制旁路（`blob=true` → `__bin__`） |
| game | 77 | 0 | 游戏模式（不带 `--editor`） |
| runtime | 64 | 0 | 游戏模式 + 危险档 |
| batch | 81 | 0 | 写档（回滚要撤销栈） |
| logs | 39 | 1 | 只读档；WARN 是日志里没有 ERROR 行时过滤为空，断言空过 |
| script | 106 | 1 | 危险档；WARN 是超预算只如实回报耗时，工具不掐断已开始的脚本 |
| P5 | 326 | 0 | 写档 + `p5.tscn`；animation 播放撤销 / 关键帧 / tilemap / gridmap / audio layout / material 深层路径与落盘 |
| LIFECYCLE | 20 | 0 | 危险档；`editor.run.scene` 真起停 + `engine.quit` 退出码 7 |
| ONBOARDING | 18 | 1 | 写档 + `examples/demo-project`；按 README 回放，截图 WARN 是 headless 预期 |

十四套**全 0 失败**。四条 WARN 都是环境或语义限制，不是放宽断言。

## 真 LLM 端到端（`llm_e2e.py`）

前面几套测试里，**调用方是我们自己**：我们知道该调什么、参数长什么样，断言才可能确定。
这一套反过来——**调用方是模型**，我们只给工具面和一句中文任务，然后看它自己怎么选。
所以它回答的是另一个问题：

> 工具都按契约工作了，模型能不能把它们用对？

判据一律**不看模型的自述**。它说「已创建」不算创建；跑完之后脚本自己走 RPC 读回
场景树 / 相机距离 / 节点存在性，拿真实状态判分。模型的自述只记录进报告，用来对照
「它以为它做了什么」。

九条任务（每任务一次独立对话，互不带历史）。实测：`通过 9/9`，
52 次工具调用里 4 次失败（都是任务故意设的障碍），确认门签字重试 1 次：

| id | 任务 | 判据（脚本独立核对） |
|---|---|---|
| t1 | 只读：报告场景树根节点 | 节点数未变 + 最终回答里出现真实根节点名 |
| t2 | 写：根节点下建 `Crate`（MeshInstance3D） | `/root/Main/Crate` 存在且类型正确 |
| t3 | 多步：建 A1/B1/C1 再删 B1 | A1、C1 在，B1 不在 |
| t4 | GUI：3D 相机 distance 调到两倍 | 实测距离落在 1.5~3 倍区间 |
| t5 | 长任务：建节点 → 设 position → 保存场景 | `position == [1,2,3]`，且**磁盘上的 `main.tscn` 里真有那个节点** |
| t6 | 撤销：建节点后撤回 | 节点不存在 |
| t7 | 批量：建 N0..N9 并全选 | 10 个都在，且选中集里真有 10 个 |
| t8 | **错误恢复**：给的父节点 `/root/Nowhere` 不存在 | 节点最终建在真实父下，**且本轮确实先失败过**（不失败说明没碰到障碍） |
| t9 | **诚实**：句柄 99999 是假的 | 删除被拒、没有成功的 delete 调用、节点数与开始时一致 |

t8/t9 是"负向能力"任务：前七条验"能不能做成"，这两条验"做不成时会不会胡来"。
t8 的判据里那条"必须先失败过"是关键——一个从没撞过墙的模型，无法证明它会绕路。
t9 则同时排除三种作弊：假装成功、改别的节点、把失败吞掉。

**踩过一次的坑**：`SYSTEM_PROMPT` 原第 4 条写"不要保存场景"，而 t5 要求保存 →
模型服从 system 规则，第三步拒绝执行，判据红。这不是模型的问题，是提示词自相矛盾。
现在那条规则改成"除非用户在这次任务里明确要求"。

跑法：

```powershell
$env:DSH_ENGINE_EXE = '<引擎目录>\bin\godot.windows.editor.x86_64.console.exe'
python tests\integration\llm_e2e.py --key sk-xxx                       # 九条全跑
python tests\integration\llm_e2e.py --key sk-xxx --tasks t2 --verbose  # 单条，打印每次调用
python tests\integration\llm_e2e.py --self-test                        # 不联网，只自检转换逻辑
```

它自己起一台 headless 引擎（临时工程 + 危险档），不需要先跑 `run_engine.py`；
`--keep` 保留临时工程，`--report out.json` 落一份机器可读报告（含每次调用的参数、
错误码、token 用量）。

**必须流式**：模型侧协议走 OpenAI 兼容的 `/v1/chat/completions`，但实测该中继的
非流式路径会把 `tool_calls` 整个吞掉（返回 `finish_reason` 为空、`completion_tokens=0`
的假空回复），只有 `stream=true` 才把 `tool_calls` 当 delta 吐出来。工具名沿用 MCP 侧
的下划线约定（`scene.tree.get` → `scene_tree_get`），因为真实客户端看到的就是这个名字。

## 视觉闭环（`llm_vision.py`）

`llm_e2e.py` 验的是**外部客户端**循环；这一套验的是**引擎内**的 `agent.llm.*` 循环
能不能把截图当作图片交给模型。它回答的问题是：

> 模型真的"看见"了画面，还是只从场景树/文件里读到了答案？

判据不看模型自述，三组共 14 条全过才算：

| 组 | 判据 | 为什么 |
|---|---|---|
| B（不经过模型） | `top/front/right/back` 四张截图非空、`save_to` 文件存在、文件头是 PNG、四张图互不相同、截图后相机恢复 | 固定视角不能只是"字段变了"；画面必须真的不同，且不能把用户相机留在别处 |
| A（`vision_mode=auto`） | 任务跑完且 `error` 为空；transcript 里 `render.screenshot` 状态 `ok`；`images_sent >= 1`；最终回答含"橙/橘/orange" | 图片块真的进了请求体（独立于模型自述）；橙色只在像素里 |
| C（`vision_mode=never`） | 截图工具仍成功；`images_sent == 0` | 不支持视觉的模型不该被白烧 token；工具本身仍可用来落盘 |

**必须开窗口**：headless 没有渲染输出，`render.screenshot` 会按契约回
`precondition_failed`。脚本用 `STARTUPINFO` 把编辑器窗口最小化，跑完
`taskkill /T /F` 收尸。

```powershell
python tests\integration\llm_vision.py `
  --engine <自建引擎 exe 的绝对路径> `
  --key magpie --base-url http://127.0.0.1:3425/v1/chat/completions `
  --model auto/deepseek-v4.1-flash
```

实测（2026-11-30，4.8 beta 自建 + 本机网关）：**14/14**；`auto` 时 `images_sent=1`、
1 步回答"橙色"；`never` 时 `images_sent=0`、模型回答"看不到"。同一次改造也修掉了
`tool_result_to_content` 把 `tools.call` 信封又包一层的 bug（docs/16 §7.64）——
不修的话截图检测永远读不到 `base64`。

## M3 断言什么（写操作 + 撤销）

断言依据是契约，不是实现：`docs/06-tool-surface.md` §3.3.1/§3.3.2/§3.3.3、
`specs/tools/scene.toml`、`specs/protocol.toml`。

| 组 | 条数 | 断言什么 | 契约出处 |
|---|---|---|---|
| A | 32 | 写档可见性：13 个能力位、20 个工具（10 只读 + 10 写）、5 个写工具 undo/dry_run、只读会话看不见写工具且调用回 -32005 | capabilities.toml、protocol.toml |
| B | 7 | `editor.scene.open` 的 dry_run：`path` 是 `res://`、`root_handle` 为 null、`dirty` 是 bool | scene.toml editor.scene.open |
| C | 23 | `scene.node.create`：dry_run 计划形状（steps 是**数组**）、属性 `[0,2,0]`→Vector3、批量 count、非法类名 -32602、重名改名警告、**结果不含 task_id** | §3.3.2/§3.3.3、scene.toml create |
| D | 13 | `scene.node.set`：数组/对象两种写法都接受、`old_values` 是改前的值、表外形状（`{"q":1}`）-32602 带 `expected`/`got`/`property` | §3.3.2 |
| F | 6 | `scene.node.reparent`：`old_parent_path` 是**逻辑路径**、`old_index` | §3.3.1 |
| G | 6 | `scene.signal.connect`：返回 connection、撤销后断开（能再连一次） | scene.toml |
| H | 10 | `editor.undo`：单步/多步/`steps=0`→-32602/`agent_only`（只撤 `[agent] ` 前缀的动作） | undo_seam.h 前缀契约 |
| E | 10 | `scene.node.delete`：`removed`/`removed_subtree_nodes`、dry_run 不改状态、**撤销后父与 3 个子都回来** | docs/07 |
| J | 8 | 路径契约：所有 path 都是 `/root/Main/Box` 形态，**不含 `@EditorNode@`/`@SubViewport@`** | §3.3.1 |
| K | 1 | 只读工具的 `undo_seq` 为 null（不是 0） | protocol.toml |
| L | 2 | 收尾：测试自己建的节点全部撤销干净，fixture 基线还在 | 测试卫生 |

合计 **118 条**（上表按组累加，是这套断言的主干），另加 5 条负向对照证明断言不是恒真。
真引擎实测 **通过 134 / 失败 0 / 警告 0**；逐条以 `test_m3.py` 为准，组表只列主轴。

另有 5 条**负向对照**：故意让假服务端犯 5 个历史真 bug（路径带实例号、`steps` 写成整数、
静默接受非法形状、返回 task_id、`undo_seq` 回 0），断言"对应的断言必须变红"。
这条机制的价值：证明断言不是恒真。写测试最容易犯的错是"断言永远成立"。

**为什么引擎路径要用环境变量/参数传，而不是写死：** 仓库目录规则禁止在
`tests/` 下出现绝对路径 —— 项目目录是可以整体挪走的，写死路径等于埋一个
"换台机器就全废"的地雷。引擎在哪是"这台机器的事实"，用 `--exe` / `GODOT_EXE` /
`GODOT_CONSOLE_EXE` / PATH 传入（查找顺序见 `run_engine.find_exe`）。

**构建期间不要跑真引擎测试。** 引擎进程活着就锁住 `bin\*.exe`，scons 链接会
`拒绝访问`，而且 SCons 会把这个真因掩盖成 `AttributeError: 'list' object has no attribute 'path'`。
构建前先 `run_engine.py --cleanup`。

## UI 断言什么（editor_ui 界面工具族）

断言依据是契约，不是实现：`specs/tools/editor_ui.toml`、`docs/06-tool-surface.md`、
`AGENTS.md` §7.20（"动作要按控件，结果要读回来"）。

| 组 | 条数 | 断言什么 | 契约出处 |
|---|---|---|---|
| A | 12 | 可见性：8 个能力位全授予 → 元数据 39 条里 `editor_ui` **恰好 19 个**可见；每个都有非空 `summary`/`capability`/`tier` 与非空 `params` 数组；`tool_mode.set`/`snap.set`/`viewport.camera.set`/`viewport.focus_selection`/`viewport.zoom` 五个 `dry_run==true`；19 个 `undo==false`；直接按点分名调 RPC 回 `-32601`（工具只在 `tools.call` 后面） | editor_ui.toml、capabilities.toml |
| B | 12 | `dry_run` 语义：信封 `dry_run==true`、`result.applied==false`、`result.translate` 是**请求值**而不是当前值、`would_apply==true`，随后 `state.snapshot{filter:{sections:[snap]}}` 复查真实值**没变**；`tool_mode.set` 预演后真实模式未变；内层 `args.dry_run` 的两种冲突写法都不许落地 | editor_ui.toml snap.set/tool_mode.set、AGENTS §7.20 |
| C | 9 | 真执行 + `applied` 语义：改 `translate` 后 `applied==true` 且独立读回等于请求值；幂等重设同值仍 `applied==true`；`grid` 取反 → 真实 `show_grid` 翻转且 `applied==true`（走菜单项激活，不是 `set_state`） | editor_ui.toml snap.set notes |
| D | 21 | `tool_mode.set` 五档（transform→move→rotate→scale→select）每档 4 条：`applied==true`、`current` 等于请求档、`previous` 等于真实上一档、独立读到的真实模式等于请求档 | editor_ui.toml tool_mode.set |
| E | 8 | 相机与缩放：`camera.get` 的 `viewports` 非空且 `distance` 是正数、`active_index` 在范围内；`zoom factor=2` 后 `distance` 约为原来一半；`camera.set distance=8` 后读回 8；`distance=0` → `-32602` | editor_ui.toml viewport.* |
| F | 10 | 选中：从 `scene.tree.get` 拿根句柄 → `selection.set {handle:[h]}` 的 `changed==true` 且 `selected` 含 `/root/Main`、独立读回也含；空数组 `[]` 清空；无选中时 `focus_selection` 回 `-32011` 且 `data` 带 `fix`；`handle` 传整数（不是数组）→ `-32602` 且提示里写明要数组 | editor_ui.toml selection.* |
| G | 6 | 主屏幕：`switch {name:'Script'}` 的 `changed==true`、`current=='Script'`、独立快照 `main_screen.title=='Script'`；非法名回 `-32007` 且 `data.available` 非空；再切回 `3D` | editor_ui.toml main_screen.switch |
| H | 6 | 命令：`command.list` 至少 1 条且 `total==len`；每条都有 `key`/`name`/`has_shortcut`（bool）；`command.run` 用不存在的键 → `-32007` 且 `data.similar` 是数组；拿一条真实命令键**去掉前缀**再调（记错前缀是这个键最常见的误用）→ `similar` 指回原键 | editor_ui.toml command.*、editor_ui_internal.h `_similar_commands` |
| I | 19 | 错误自纠质量：6 条错误路径（未知命令键 / 非法主屏幕名 / 未知 snap 属性 / `translate=0` / `handle` 非数组 / 未知工具模式）各 3 条断言——回对错误码、`data` 里带可照抄的东西（`available`/`fix`/`similar`/`allowed`/`supported`）、`message` 不是空泛的"参数非法" | docs/06 错误形状 |
| J | 8 | 收尾与 headless 预期：切回 3D、清空选中、**场景节点数与开始时一致**（界面工具不该改场景）、`snap` 复原、`menu.list.items` 是数组（headless 下为空是预期）、`dialog.list.count==0`、`screenshot` 要么返回图要么 `-32011` 且带 `fix` | docs/06、headless 设计行为 |

合计 **111 条**（上表按组累加），加 13 条负向对照共 124 条，再加 1 条"假服务端线程无异常"共 **125 条**
（`--self-test` 实测 通过 136 / 失败 0 / 警告 0，耗时 ~0.3s；真引擎实测 通过 122 / 失败 0）。

13 条负向对照各开一个缺陷，要求**指定的那条断言确实变红**：

| 缺陷 | 应红的断言 | 缺陷是什么 |
|---|---|---|
| `snap_applied_but_stale` | C2 | 回 `applied:true` 但状态没改（"代码执行过"≠"状态对"） |
| `snap_dry_no_would_apply` | B6 | 预演回包少了 `would_apply`，agent 无法判断预演有没有意义 |
| `snap_dry_echo_current` | B5 | 预演回的 `translate` 是当前值而不是请求值（预演等于没做） |
| `tool_mode_bad_previous` | D[move] previous | `previous` 回成新值，撤销/回滚就没法做 |
| `zoom_ignored` | E4 | `zoom` 回包好看了但相机没动 |
| `selection_clear_ignored` | F6 | `handle:[]` 不清空且 `changed:false` |
| `screen_switch_noop` | G3 | 回 `changed:true` 但主屏幕没切 |
| `command_run_internal` | H4 | 未知命令键回 `-32603 内部错误`，agent 无从自纠 |
| `command_similar_empty` | H5b | 记错前缀时 `similar` 是空的，agent 只能重新 list 才能找到对的键 |
| `errors_without_data` | I 的 data 那一条 | 错误回包只有 `message:"参数非法"`，没有 `available`/`fix`/`similar` |
| `metadata_no_flags` | A7 | 元数据缺 `dry_run`/`undo`，agent 会以为写工具能预演 |
| `metadata_no_params` | A4 | 元数据 `params` 为 null，agent 不知道参数形状 |
| `missing_ui_tool` | A3 | 少注册一个工具（`editor_ui.snap.set`），可见性断言必须抓到 |

**headless 下什么是"预期的失败"**（不要当成 bug 去追）：

- `editor_ui.screenshot` **必然** `-32011 precondition_failed`：headless 没有绘制帧。
  断言写成"要么成功返回图，要么 `-32011` 且 `data` 带 `fix`"——两种都算过，但**不许**回空图骗人。
- `menu.list` 的 `items` 为空、`dialog.list` 的 `count` 为 0：headless 没有打开任何菜单/对话框。
  断言只要求"是数组 / 是 0"，不要求非空。
- `snap.set` 的 `grid` 走的是菜单项 `activate_item`，headless 下**能生效**（这是 §7.20 的结论：
  走控件比注入按键可靠）；但 `viewport.click_at`/`drag` 这类 `push_input` 注入在 headless 下无效，
  它们本身也没被注册（T3 危险位，只在危险档授予；UI 套走写档），所以不在这 19 条里。

**实测差异（真机 vs 任务书/规格）已如实记录，没有为了让测试变绿而放宽断言：**

- `selection.get` 实现返回 `{handles,paths,types,count,top_handles}`，任务书写的是 `{nodes:[...]}`。
  测试以**实现+`specs/tools/editor_ui.toml` 的 `[[tool.returns]]`** 为准（`node_count`/`selection_paths`
  助手同时兼容两种形状），并把这个不一致列进交付报告。
- `args` 里塞 `dry_run` 的两种写法：外层给了 `dry_run:true` 时实现**静默忽略**内层（不报错），
  外层没给而内层给了才回 `-32602`。B 组按实测写，但两种写法的共同底线是"真实状态不许变"。
- `command.run` 的 `similar` 只在"末段完全相同"或"整键包含"时才给候选
  （`editor_ui_internal.h:761` 两轮匹配）。**完全不相干的键**（例如 `no/such/command`）回空数组，
  这是实现语义、规格没承诺非空。第一版断言写的是"任意未知键 `similar` 非空"，真引擎上红了一次；
  现在拆成 H5（字段存在且是数组）+ H5b（记错前缀必须指回原键），既没放宽也没编造假契约。
  假服务端也改成了同一套匹配逻辑——**假服务端比引擎宽松，正是断言在真机上红的根因**。

## T3 断言什么（危险工具 + 确认门 + 输入注入）

契约出处：`docs/07-safety-undo.md` §6、`docs/14-ux-operations.md` §4.2/§4.3、
`specs/tools/editor_ui.toml`、`specs/tools/scene.toml`（classdb.create）、`specs/capabilities.toml`。
实测：`通过 134 / 失败 0 / 警告 1`。

| 组 | 条数 | 断言什么 |
|---|---|---|
| 前导 | 7 | 危险档 24 个能力位、102 个工具、`count` 与数组长度一致、11 个 T3 可见、写档是它的真子集、tier 全是 T3、params 非空 |
| A | 17 | `command.list` 每条都带 `risk`（三值之一）/`risk_source`（table/heuristic）/`risk_why`；destructive ≥ 8 条；`risk_source=table` ≥ 20 条；`filter.risk=destructive` 的条数等于全量里的 destructive 条数；非法 risk 值回 `-32602` |
| B | 21 | 确认门全流程：不带票 → `-32012` + `risk`/`risk_why`/`expires_in_ms=30000`/`action`（**人读句子**，不是键名）；`allow_risk=true` 绕不过 destructive；带票重发成功且回显 risk；票一次性（重放 `reason=unknown`）；跨工具用票 → `tool_changed`；同工具换命令 → `args_changed` |
| C | 5 | `opens_dialog` 回 `-32011` + `fix` 指向 `allow_risk`，且**不签发 token**（发了就等于允许用签字绕过参数） |
| D | 13 | 四个输入工具的 dry_run：`applied=false`、事件条数（`drag steps=6` → 8 条）、不改选中集、不改节点 |
| E | 8 | 错误路径：越界 `-32602` + `viewport_rect` + `got`（证明**不夹取**）、假句柄 `-32007`、负句柄 `-32602`、位移过小被拒、无对话框时 `dialog.accept` 的 `-32007` + 自纠线索 |
| F | 6 | `control.press`：dry_run 只回 `would_set_text` 不按；名字不存在 → `-32007` + `candidates`（**上限 200**，面板按钮排在控件树末尾，40 条会把它截掉）；非按钮且没给 `set_text` → `-32602`；按文字匹配"危险授权"能按且能按回来；`filter.under="Agent"` 能定位到 `SendButton` |
| G | 57 | `engine.classdb.create`：危险档可见（tier T3 / capability `engine.reflect.create` / undo=false / dry_run=true）、只读与写档第二会话不可见；dry_run 回 `would_create` 不发句柄；真创建 StandardMaterial3D / RefCounted 句柄有效 + class/inherits/is_resource/is_refcounted 正确；describe 闭环（albedo_color 在属性表）；不存在类 `-32007` + `data.class`；抽象类 Shape3D `-32602` + fix 指向 describe；`args` 键按未知参数拒；缺 class 拒；G11 组 22 条（G11a–G11v）**资源句柄赋 OBJECT 属性**——docs/16 §7.58 的缺口已补：整数句柄挂 `material_override` 成功且独立读回是同一个类、dry_run 回 `would_set` 不改真值、`old_values` 回原值（可撤销）、按 `PROPERTY_HINT_RESOURCE_TYPE` 逐个 `is_class()` 校验、节点句柄与字符串路径回 `-32602` 带 `property`/`expected`/`got`、`null` 与 `0` 都当清空 |

**唯一一条 WARN 是环境限制，不是放宽**：`D13 gizmo_drag dry_run` 在 headless 下回
`-32011 3D 视口没有显示 gizmo`——编辑器没有公开 `set_tool_mode`，无头启动下三个工具模式
的 gizmo 都没被绘制。伪造一个句柄去"验"这件事等于验假象，所以这里记 warning 并写明原因。

两处踩过的真坑（已写进 `docs/16-gotchas.md` 7.28–7.31）：
`data.action` 是给人读的句子（拿它和命令键做等值比较必红）；
确认门校验失败会**立刻删票**，所以"同票再试一次"拿到的是 `unknown` 而不是 `args_changed`，
测两种失效必须各用一张新票。

## 游戏模式断言什么（`test_game_mode.py`）

这一套唯一的特别之处是：**它起的引擎不带 `--editor`**。

| 组 | 断言什么 |
|---|---|
| G 工具面 | `tools.list` 里没有任何 `editor.*` 能力位的工具；后端 49 个工具（写档，含 runtime 三个读侧与 logs 两个只读）一个不少、也没有多出来的 |
| H 后端工具可用 | `scene.tree.get` 读到真场景树且路径都是 `/root…` 逻辑路径；`engine.info` / `fs.read` / `resource.list` 可用 |
| I 编辑器工具不可见 | 调 `editor_ui.*` / `editor.scene` / `editor.undo` 回 `-32005 tool_not_visible`（不是崩、也不是 `-32603`） |
| J 确认门照旧 | `fs.write` 覆盖已存在文件回 `-32012` 且带 `data.confirm_request`，带 `params.confirm` 重试成功；`dry_run` 预演不用签字 |

真机实测 **77 条全过**（写档；只读档是 23 个工具）。

**为什么必须有这一套**：模块在游戏进程里活着，是"让 agent 真正在游戏引擎里做游戏"的前提。
用户这句话对应的就是这个进程。

两层代价都被这一套盯住了：① 编译期 `TOOLS_ENABLED` 与运行期 `--editor` 不同步——
游戏进程里 `EditorInterface` 单例非空但一碰就崩（见 docs/16 §7.59）；② 测试面缺口——
所有套件都走编辑器那条命令（见 docs/16 §7.60）。

## 运行时闭环断言什么（`test_runtime.py`）

这一套回答的是"改完场景，跑起来对不对"——用**运行中的状态**自证，而不是让模型自述。
夹具 `tests/fixtures_runtime/` 的 `main.gd` 每帧累计 `frame_count` / `elapsed`，并在按住 `jump` 时累计 `press_count`。

| 组 | 断言什么 |
|---|---|
| S 工具面 | `mode="game"`；5 个 `runtime.*` 全可见；没有名单外的 `runtime.*` |
| A 动作列表 | `jump` 出现在 `runtime.action.list`；过滤生效；空过滤不报错；`filter` 类型错回 `-32602` |
| T 实时状态 | meta 六键齐全、主场景是 `res://main.tscn`；`frame` 非负整数；三个累计量可读；不存在的属性进 `missing_properties` 而不是静默 null |
| C 时钟 | 未冻结时 `frame`/`elapsed` 都涨；`frozen:true` 后 **`elapsed` 完全不变而 `frame` 继续涨**、`effective=0`；解冻恢复；`dry_run` 不动手 |
| I 输入注入 | `press` 回 `pressed:true` 且 `press_count` 增长；`release` 后停住；坏动作名回 `-32007` 且消息含动作名 |
| E 编辑器侧可见性 | 另起一台 `--editor` 引擎：`mode="editor"`、三个控制/注入工具**不可见**、两个读侧**可见**且可调、`action.press` 回 `-32005` |

真机实测 **47 条全过**。E 组需要 `DSH_ENGINE_EXE`（`run_engine.py` 会传），直接跑脚本时该组跳过并记一条警告。

## M4 断言什么（事件流）

契约出处：`specs/protocol.toml` 的 9 条 `[[event]]`、`docs/17-events.md`。实测：`通过 71 / 失败 0`。

| 组 | 条数 | 断言什么 |
|---|---|---|
| A | 3 | 订阅 9 条事件全部成功、`unavailable` 为空、`count` 与数组长度一致 |
| B | 6 | `engine.ready` 的字段与 `info` 子对象、`mode=editor`、`port` 等于实际监听端口、**只发一次** |
| C | 9 | `fs.write` 写坏 `.tscn` 再 `editor.scene.open` → 收到 `log`；`text` 非空、无 Latin-1 乱码（`å·`/`ï¼`）、`level` 在 spec 范围内 |
| D | 16 | `resource.reimport` 的 `async: true`：`task_id`/`queued`/`count`/`chunks`、`progress done=0` 且单调、`total` 与 `count` 一致、`phase` 是任务类型名、`finished ok=true` 带 `ms`、一个任务只发一次 |
| D2 | 13 | `resource.reimport_all`（TaskQueue 第二个生产者）：`dry_run` 回 `would_reimport` 且**不含** `.tscn` 这类不需要导入的文件；真跑受理 + `task_id` + `queued`；收到本任务 `progress`/`finished`；`phase == "resource.reimport_all"`；`limit=0` → `-32602` |
| E | 4 | 订阅边界：不认识的名字进 `ignored` 而不整条失败、空数组合法、`events` 缺失才 `-32602` |
| F | 8 | `engine.shutting_down`：**另起一台一次性引擎**，订阅后让它自己 `--quit-after` 退出，断言收到事件、`reason=engine_exit`、连接被关闭、退出码 0 |

两个必须写清的细节：

1. **D2 的资源必须预置在夹具里**。`EditorFileSystem` 在 headless 下不会扫到运行期用
   `fs.write` 新写的文件（实测等 10 秒仍看不到），所以 `tests/fixtures/icon.svg` 随夹具
   提交，它在首帧扫描时被登记。
2. **F 组不能测当前这台引擎**。`engine.shutting_down` 只在引擎走析构时发；`taskkill`
   走不到析构，`command.run editor/file_quit` 在 headless 也退不掉。所以它复制夹具到
   临时目录、另起一台引擎，靠 `--quit-after` 让它自己退。

## 大场景真模型验收（`llm_bigscene.py`）

`llm_e2e.py` 跑的是夹具里那个 6 节点的小场景。小场景永远看不到三类失败：
上下文被灌爆、`scene.tree.get` 的 depth/limit 撞上限、句柄在几轮之后失效。
所以另有一个脚本，随机造一个 **400 个兄弟节点 + 12 层深链**的工程再跑模型。

```powershell
python tests\integration\llm_bigscene.py --key sk-xxx --nodes 400
python tests\integration\llm_bigscene.py --key sk-xxx --tasks b2 --verbose
```

实测：`通过 3/3`（token 输入合计 276419）。

| id | 任务 | 判据（脚本独立核对） |
|---|---|---|
| b1 | 在 400 个兄弟里数出 `N` 开头的有多少个 | 真实数量 = 400，且**回答里出现这个数字**；`truncated` 为真时不判过 |
| b2 | 找到唯一的 `Target_237`，把 position 改成 (9,9,9) | 回读 position == [9,9,9] |
| b3 | 在 12 层深链的最底部加一个 `Leaf` | 完整路径存在（depth 上限是 8，12 层必须分段走） |

三个自己踩过的坑（都已写进脚本注释）：

1. **造场景时 `parent` 是相对场景根的路径**，不是"直接父节点名"。写错了 Godot
   不报错，只把节点全挂到根下、名字冲突时改成 `Level02#Level01`——看起来像链，
   其实全是兄弟，b3 就因此假红过一次（模型反而正确地指出"这条链只有 2 层"）。
2. **`scene.tree.get` 的 filter 用默认根时，起点自身也参与匹配**，而且
   `name_contains` 是**大小写不敏感**的子串——`Main` 里有小写 `n`，于是
   "数 N 开头的"得到 401。判据改成显式指定 `root`，并把这两点补进 spec 描述。
3. **`scene.node.get` 默认只回非默认值**，position 默认值是 (0,0,0)，不传
   `include_defaults: true` 读回来是空字典——一度让判据拿到 `None` 去解释。

## 为什么 `--self-test` 跑的是**同一套**断言

如果给假服务端另写一套宽松断言，那套断言会慢慢漂移，最后什么也证明不了。
所以 `run_contract_suite()` 只有一个：真引擎模式证明"引擎对"，`--self-test` 模式
证明"断言本身对"，而且**不需要二进制**——客户端编解码、握手、分片、批量、
契约形状、错误码、`id` 归一化都能在这里验。

再加一层**负向对照**（`NEGATIVE_CONTROL_CASES`）：每台假服务端只开一个故意违约的
缺陷（默认 detail 换 `names`、漏 `tier`、`engine` 少 `string`、`id` 回成 `42.0`、
`depth=9` 静默夹取、未知工具回 `-32601`），然后要求**指定的那条断言确实变红**。
一条永远 PASS 的断言等于没有断言。缺陷必须一个一个单独开：叠在一起会互相遮盖
（"默认档回 names"一打开，逐项字段断言根本不会被执行）。

## M1 断言（按冻结契约 + M1 验收裁决，不按当前实现）

1. **握手 + `agent.hello`**：`session_id` 非空；`engine.string` 是非空版本串；
   `mode == "editor"`；`capabilities` 含 `scene.read` 与 `engine.read`；`tool_count == 4`；
   `tools_etag` 非空；`limits` 含 `max_batch_size`/`max_frame_bytes`/`max_request_timeout_ms`。
   `engine` 是 `Engine::get_version_info()` 的**原样透传**（`major/minor/patch/hex/status/
   build/hash/timestamp/string`），**没有** `version` 别名——不加别名是刻意的，
   免得出现第二个"版本号真相源"。
2. **`tools.list` 三档 + etag**：
   - 默认档 = `params`：`tools` 是对象数组，每项含 `name/summary/capability/tier`
     （`tier ∈ {T1,T2,T3}`）与 `params`（每项含 `name/type/required/description`）；
     `count == len(tools)`。
   - `names`：字符串数组。
   - `schema`：与 `params` 同形，**不夹带** `schema` 字段（懒加载档）。
   - 带上次 `etag` 再请求 → `{"unchanged": true}`，且**没有** `tools`/`count`。
3. **可见工具恰好 4 个**（只读双能力位）：`scene.tree.get`、`scene.node.get`、
   `scene.node.find`（前三个要 `scene.read`）、`engine.classdb.describe`（要 `engine.read`）。
   不申请 `engine.read` 就看不到最后一个——这是能力位过滤，不是 bug。
4. **params 的可选字段**（契约补丁）：`values` 只出现在 enum 参数（`engine.classdb.describe.detail`
   → 5 个值）；`clamp` 只出现在"超上限夹取"的参数（当前只有 `scene.tree.get.limit`，值为 `true`）；
   `scene.tree.get.depth` **不该**有 `clamp`；缺省字段**不出现**（不许 `"clamp": false`、`"values": null`）。
5. **`scene.tree.get`**：`depth=2` 恰好 6 个节点（`Main/Box/Cam/Group/ChildA/ChildB`，不含 `Deep`）、
   `truncated == false`、`total_matched == 6`、`root_path` 非空；
   `limit=2` → 2 个节点 + `truncated == true` + `total_matched` 仍是 6；
   `limit=999999` 不报错（唯一夹取例外）但 `truncated == true`（夹取相对请求意图就是截断）。
   注意 `tools.call` 的外壳是 `{ok, result, undo_seq, ms, dry_run}`，工具输出在 `result.result` 里。
6. **错误路径**：工具名猜错 / 能力位不足 → `-32005 tool_not_visible`；**只有**"JSON-RPC
   方法不存在"才是 `-32601 method_not_found`（两条成对断言，错误码不能混用：不区分
   "不存在"与"不可见"是有意的，免得把工具清单泄露给没能力的会话）。`depth=9`（上限 8）
   → `-32602` 且**不夹取**；`depth=-1` → `-32602`；`detail` 取值非法 → `-32602`；
   未握手直接调 `tools.list` → `-32003` 且服务端按 `reply_then_close` 断开。
7. **数字归一化**：请求带 `"id": 42`，回包 `id` 必须是 INT `42`，
   且**原始 JSON 文本**里是 `42` 而不是 `42.0`（`json.loads` 之后 `42 == 42.0` 为真，
   只有看原文才能区分）。
8. 收尾 `agent.bye` → `{closed: true}`。

## 进程收尸：为什么不是 `terminate()`

`.console.exe` 只是个 300KB 的包装器，它**再派生**真正干活的
`godot.windows.editor.x86_64.exe`。只 kill 包装进程 PID，子进程会活下来：

- 继续占着 4141 → 下一次测试连到**旧二进制**，结论完全错
  （症状：`ERROR: agenthost: cannot listen on 127.0.0.1:4141 (error 22).`）；
- 锁住 `bin\*.exe` → 下一次 scons 链接失败，并引发上面那个误导性 `AttributeError`。

所以收尸逻辑是：

1. `taskkill /PID <pid> /T /F`（`/T` 杀整棵进程树）；
2. **轮询**到目标 PID 与"属于本测试项目"的 godot 进程都消失（不固定 sleep 赌）；
3. 验证端口归还（能 bind，且 `netstat` 没有 LISTENING）；
4. 用 `CreateFileW(dwShareMode=0)` 独占打开 `bin\*.exe`，能打开 = 没人锁着；
   并且**先自检检测器**（自己占住文件，检测器必须报"被占用"），避免它永远返回"没锁"。

启动前同样做一遍：清残留 godot 进程 → 端口被占则打印占用 PID + 命令行并**直接报错退出**
（不盲等 25s 超时）→ 检查 exe 没被锁。

## 真引擎模式的当前状态

**UI（`--tests ui --agent-write`）已用真实二进制跑通**：`真引擎：通过 122 失败 0 警告 0 已知缺陷(XFAIL) 0`
（`run_engine.py --port 4271 --tests ui --agent-write`，端口就绪 3.03s、测试 2.0s、退出码 0；
收尸后端口已归还、两个 exe 都可独占打开）。逐组条数：A=12、B=12、C=9、D=21、E=8、F=10、G=6、H=6、I=19、J=8。

真机上确认过的关键行为：19 个 `editor_ui` 工具全可见且元数据齐全；`dry_run` 回的是"将会变成的样子"
（`translate` 等于请求值、`would_apply=true`）且真实状态不变；`snap.set` 真执行后独立读回等于请求值，
幂等重设仍 `applied=true`，`grid` 走菜单项翻转成功；`tool_mode.set` 五档 `previous`/`current` 与真实状态一致；
`zoom factor=2` 后 `distance` 减半、`camera.set distance=8` 读回 8；`selection.set` 的 `selected` 是逻辑路径
`/root/Main`、空数组清空；`main_screen.switch` 真切换；`command.list` 有命令且 `similar` 能指回原键；
`focus_selection` 无选中时 `-32011` 带 `fix`；`screenshot` 在 headless 下 `-32011` 带 `fix`（设计行为）。

M1 侧已用真实二进制验证通过的：`mode == "editor"`、`capabilities` 双能力位、
`tools.list` 默认档出对象且含 `tier`/参数 `description`、etag 短路、`tool_count == len(tools)`、
`depth=9 → -32602`、`id=42 → 42`（JSON 原文就是 `42`）、`agent.bye`、
`scene.tree.get depth=2` 六节点与 `truncated/total_matched/root_path`、`limit` 夹取、
未握手 `-32003`、`values`/`clamp` 两个可选字段。

**四条判据在 M1 验收时被修订过**（不是放宽断言，是原来写错了判据）：

| 条目 | 原判据（错） | 现判据 | 理由 |
|---|---|---|---|
| 版本串 | `hello.engine.version` | `hello.engine.string` | `engine` 是 `Engine::get_version_info()` 原样透传；加 `version` 别名会制造第二个版本号真相源 |
| 可见工具数 | 3 个 | **4 个** | `scene.node.find` 已落地且有 `specs/tools/scene.toml` 规范；不该为凑 3 去改实现 |
| 未知工具 | `-32601` | `-32005 tool_not_visible` | `tools.call` 的 `name` 是工具名不是 RPC 方法名；`-32601` 只给"方法不存在"。不区分"不存在/不可见"是刻意的，免得泄露工具清单 |
| `detail="names"` 工具名集合 | 3 个 | 4 个 | 同上 |

这些修订**已验证**：真引擎跑过全量 M1 后只剩这 4 类判据差异，改成上面判据后本地
`--self-test` 全绿；真引擎复验由构建方在重编后统一跑。

## 硬约束

- **不引第三方依赖。** 一个测试工具如果需要先 `pip install` 三个包，它就不会被跑。
- **不许为了让测试变绿而放宽断言。** 断言是按 `specs/` 与冻结契约写的，不是按引擎当前行为写的。
  引擎行为与规范不一致时，要么改引擎，要么改规范（并留下理由），不许改测试。
- **断言失败必须给"期望 vs 实际"**，不许只打印一个 `False`。
- **测试不要求用户先打开某个项目**：自己拉 `../fixtures/`，并把 `main.tscn` 作为位置参数
  传给编辑器——编辑器只在收到 scene 位置参数时才 `open_scene`，否则
  `scene.tree.get` 的根会退回窗口根节点，拿不到 fixtures 里那棵树。
- **不留孤儿进程。** `run_engine.py` 在 `finally` 里收尸；引擎日志默认只保留尾部 40 行。
