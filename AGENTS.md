# AGENTS.md — agent 工作入口

> 给 AI agent 读的唯一入口。人请读 [README.md](README.md)。
> 本文件是**硬规则**，不是建议。与其它文档冲突时，以本文件为准。
> **接手一个已经在跑的会话**：先读 [HANDOFF.md](HANDOFF.md)（现状、从哪继续、环境路径）。

---

## 0. 三十秒定向

你要在 **Godot 4.8 引擎** 里做 **agent 的工具能力**。性能优先。

```
engine/godot/            ← 上游 Godot 源码的挂载点。本机 engine/godot 不存在：
                           实际是 D:\godot-master\godot-master 反向 junction 本仓库的模块。
                           除 patches 外【禁止手改】
engine/modules/agenthost/← 我们写的 C++ 引擎内模块，编译进引擎。这里是主战场
control-plane/           ← Rust 侧车：MCP server / LLM 编排 / 策略。独立进程
docs/                    ← 设计文档，编号 00–20，INDEX.md 是地图
specs/                   ← 机器可读契约（toml）。改行为必须同步改这里
tools/                   ← 校验与生成脚本（Python，无第三方依赖）
tests/unit/              ← 纯 Python 单测（不启动引擎，秒级）
tests/integration/       ← 端到端测试（纯标准库 Python + 真引擎）
examples/                ← 给人照抄的示例工程（demo-project / plugin-prototype）
benchmarks/              ← 基准设施
```

## 1. 开工前必读（按顺序，别跳）

1. 本文件
2. [docs/10-directory-rules.md](docs/10-directory-rules.md) — 文件放哪儿
3. [docs/04-architecture.md](docs/04-architecture.md) — 分层与依赖方向
4. 你要改的那一层对应的文档（06 工具面 / 05 协议 / 07 安全 / 08 性能）

## 2. 十条硬规则

1. **不许改 `engine/godot/`**。需要改引擎行为 → 写 `engine/patches/NNNN-*.patch`，
   并**同时**给同名的 `.md`（30 行以内：为什么必须改上游、改了哪几行、上游修复后怎么撤）
   与一条 `adr/NNNN-*.md`（见 [engine/patches/README.md](engine/patches/README.md)）。
   直接改 submodule 里的文件会让上游 rebase 变成地狱。
2. **新功能先加在 `engine/modules/agenthost/` 或 `control-plane/`**，不要往 `core/`、`scene/`、`servers/` 里塞。
3. **依赖方向单向**：`control-plane` → 线协议 → `agenthost` → 引擎 API。**不许反向**。
   `agenthost` 里不许出现 MCP 概念、不许读环境变量里的 API key。
   **LLM 只有一处、写死在这两个文件里**：`dispatch/dispatcher_llm.cpp` + `dispatch/llm_stream.cpp`
   （引擎内循环，见 docs/04 §10、docs/05 §6.1）。它为了编辑器面板能自己干活，可以发
   HTTP/SSE、可以持有 `EditorSettings` 里的 api_key；除此之外 `agenthost` 里出现第二处
   HTTP/LLM/密钥逻辑 = 拒绝合并（HTTP 头白名单由 `check-layout.py` 检查），
   外部编排（MCP、多模型、策略）仍然只属于 `control-plane`，理由见 ADR 0007。
4. **所有会改场景/资源的工具，必须走 `UndoRedo` 事务**。裸改属性 = 拒绝合并。见 07。
5. **默认只读**。新增工具必须声明 `capability`，未声明的工具在 `read-only` 会话里必须不可见。
6. **热路径不许用 GDScript**。工具分发纯 C++；GDScript 只在"用户脚本执行"这一个工具里出现。
7. **不许 `#include` 控制面的东西**，不许引入新第三方依赖，除非先在
   `engine/modules/agenthost/thirdparty.md` 登记理由（该文件尚未创建，第一次引入依赖时补上）。
8. **改协议必须同步**：`docs/05-protocol.md` + `specs/protocol.toml` + `control-plane` 的 client 类型 + 一个 golden test。
9. **改工具面必须同步**：`docs/06-tool-surface.md` + `specs/tools/*.toml` + `tools/check-layout.py` 通过。
10. **交付前跑**：`python tools/check-layout.py`（必须 0 error）+ 对应层的构建/测试。

## 3. 构建与验证命令

这些是**本机实测通过**的命令，不是示意。

```powershell
# 目录规则校验（秒级，随时可跑）
python tools/check-layout.py

# 协议生成物是否最新（改了 specs/protocol.toml 或 capabilities 相关后必跑）
python tools/gen-protocol.py --check

# 引擎。必须在 D:\godot-master\godot-master 里跑（那是真实的 Godot 检出，本仓库反向 junction 模块）
cd D:\godot-master\godot-master
$env:PYTHONPATH="$env:TEMP\scons_pkg"
& D:\Dev\Python315\python.exe -c "import sys; from SCons.Script import main; sys.exit(main())" `
  platform=windows target=editor accesskit=no d3d12=no -j6
```

**构建树必须先打 `engine/patches/*.patch`**：补丁 0002 不应用时，
`tools/builtin/runtime/runtime_tools.cpp` 的 `Engine::is_frozen_time_scale()` 编译不过
（4.8 beta 只有 setter，`freeze_time_scale` 是 protected）。

三个参数不是可选的：`accesskit=no`（本机缺 accesskit 依赖，否则 configure 阶段直接报错）、
`d3d12=no`（缺 d3d12 SDK）、`-j6` 而不是 `-j20`（每个 cl.exe 实例约 1.2–1.8GB；
本机 `-j14` 会随机出现无输出的 `Error 1`，疑似内存压力，`-j6` 稳定）。

**构建前必须杀掉残留引擎进程**，否则链接失败 `拒绝访问` 会被 SCons 掩盖成假错误：

```powershell
Get-Process godot.windows.editor* -ErrorAction SilentlyContinue | Stop-Process -Force
```

构建日志**写到仓库外**（`$env:TEMP`），仓库内出现 `*.log` 视为违规。

```powershell
# 控制面
cd E:\GitHub\我的项目\godot-agent-main\control-plane
cargo test --workspace --offline   # 当前：181 passed（protocol 12 + schema 18 + client 58 + mcp 53+2 + agentctl 20 + 其它）
cargo clippy --all-targets
```

端到端（真引擎 + 真 WebSocket）：

```powershell
# 一次跑完：起引擎 → 握手 → 读场景 → 收尸（CI 用这条）
python E:\GitHub\我的项目\godot-agent-main\tests\integration\run_engine.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe --port 4141
# 写操作 + 撤销那条链路（必须带 --agent-write，否则写工具在 tools.list 里根本不出现）
python E:\GitHub\我的项目\godot-agent-main\tests\integration\run_engine.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe --port 4141 --agent-write
# 危险档（T3 输入注入 + dialog.accept）。选 t3 会自动追加 --agent-allow-danger
python E:\GitHub\我的项目\godot-agent-main\tests\integration\run_engine.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe --tests t3
# 不需要引擎的回归网（假服务端，秒级，改断言时跑这个）
python E:\GitHub\我的项目\godot-agent-main\tests\integration\run_all.py --self-test-only
# 纯 Python 单测（不启动引擎，秒级；路径/帧/schema/JSON 数字）
python E:\GitHub\我的项目\godot-agent-main\tests\unit\run.py
# 上手流程回放（起真引擎，按 demo-project README 跑三条任务）
python E:\GitHub\我的项目\godot-agent-main\tools\onboarding-check.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe --port 4341
# 真模型端到端（可选，要 API key + 网络；判据由脚本走 RPC 独立核对，不看模型自述）
python E:\GitHub\我的项目\godot-agent-main\tests\integration\llm_e2e.py --key sk-xxx
# 大场景（400 兄弟 + 12 层深链），压上下文与 depth 上限
python E:\GitHub\我的项目\godot-agent-main\tests\integration\llm_bigscene.py --key sk-xxx --nodes 400
```

手工起引擎调试时注意：`--agent-write` 开写档（默认只读）；收尸必须
`taskkill /PID <pid> /T /F`——`.console.exe` 会派生真正的 `.exe` 子进程，
只杀包装进程会让端口一直被占、`bin\*.exe` 一直被锁（下一条 scons 就报"拒绝访问"）。

**提交前跑一次**（几秒，不需要引擎；装了 hook 的话 git 会自动跑）：

```powershell
python E:\GitHub\我的项目\godot-agent-main\tools\pre-commit.py          # 目录规则 + 两份生成物 + Python 语法 + 禁用文件 + cargo test
python E:\GitHub\我的项目\godot-agent-main\tools\pre-commit.py --skip-rust   # 只跑不需要 Rust 的部分（约 2 秒）
```

想让它每次提交自动跑：往 `.git/hooks/pre-commit` 放两行（`#!/bin/sh` + `exec python tools/pre-commit.py`）。
**不要**用 `git config core.hooksPath` 指向一个仓库内目录——那个目录要么得跟着登记进
`specs/layout.toml`（否则 check-layout 报未登记），要么就得先存在；`.git/hooks` 是本地状态、
不进版本库，最省事。

agent 给自己改完代码后，先跑自开发闸门（不启动引擎）：

```powershell
python tools/self-dev.py check     # 目录 + 两份生成物 + Python 单测 + 集成自检 + cargo test
python tools/self-dev.py rust      # Rust 红了，单独看完整失败与下一步
python tools/self-dev.py bundle    # 离线备份到 dist/backup-*.bundle，不联网
python tools/self-dev.py github    # 只看远端；--push 才推送（没有远端就打印配置命令）
```

`check` 不等于真机验收：M1/M3/P5/T3/game 仍按本节上面的 `run_engine.py` 跑。

CI（`.github/workflows/ci.yml`）跑的是**不依赖引擎**的那一半：目录规则、两份生成物、
Python 语法、`cargo test`。真机集成测试**不在** CI 上跑——托管 runner 没有自建引擎
二进制，硬跑必然红，而永远红的 job 比没有 job 更糟。这类测试在本地跑（上面那几条）。

想先看"这东西到底能干什么"，起 `examples/demo-project`：三条新手任务的完整请求体
与真实回包都写在它的 README 里，不用先读 docs。

环境（实测值）：Windows / MSVC 14.44（`D:\Dev\VSBuildTools`）/
Python 3.15.2（`D:\Dev\Python315\python.exe`；PATH 里的 `python` 是沙箱 3.13，别用它跑仓库脚本）/
SCons 4.11.1（`pip --isolated install --target %TEMP%\scons_pkg`，Godot 要求 ≥4.4）/
rustc 1.100.0（`D:\Dev\cargo\bin`）。机器：i5-14600KF 20 线程 / 32GB。

## 4. 常见任务该改哪里

| 任务 | 改这里 | 别忘了 |
|---|---|---|
| 加一个工具 | `engine/modules/agenthost/tools/` | 注册到 registry + specs/tools/*.toml + docs/06 |
| 改协议字段 | `engine/modules/agenthost/protocol/` | docs/05 + specs/protocol.toml + golden test |
| 加能力位 | `specs/capabilities.toml` | docs/07 + 两端的枚举 |
| 改性能热点 | 先跑 `benchmarks/` 拿数 | docs/08 的预算表要更新 |
| 修引擎自身 bug | `engine/patches/` | patch + 同名 `.md`（30 行内）+ 一条 ADR（数据类补丁的 30 行豁免见 ADR 0006）；来源问题记在 `.md` 里 |
| 加控制面能力 | `control-plane/src/` | 不许改引擎侧接口来迁就它 |

## 5. 不许做的事

- ❌ 在 `engine/godot/` 里直接改文件（用 patch）
- ❌ 把 LLM/HTTP/密钥逻辑写进 `agenthost`——唯一例外是 §2.3 写死的那两个文件；
  key 只许住 `EditorSettings`，不许从环境变量读
- ❌ 绕过 UndoRedo 直接 `set()` 场景节点
- ❌ 新增 `utils/`、`misc/`、`common/`、`helpers/` 这类含糊目录（校验器会拒）
- ❌ 未测量的"优化"：改热路径前必须给出 `benchmarks/` 的前后对比数字
- ❌ 把 `docs/` 写成长篇散文——每篇只讲一个主题，表格优先

## 6. 不确定时

1. 先 `grep` 真实代码，不要猜 API 签名。引擎 API 以 `engine/godot/core|scene|servers|editor` 的
   头文件为准，`doc/classes/*.xml` 只是线索。
2. 先看 `engine/godot/modules/jsonrpc/` 和 `engine/godot/modules/gltf/` 作为模块写法范本
   （前者是协议类，后者是带 editor 插件的模块）。
3. 关键机制索引（已核实）：
   - 跨线程投递到主线程：`MessageQueue::push_callablep` / `push_set`（`core/object/message_queue.h:107,118,119`）
   - 安全对象句柄：`Object::get_instance_id()`（`core/object/object.h:637`）、`Object::get_instance(ObjectID)`（`:916`）
   - 反射生成 schema：`ClassDB::get_method_list`（`core/object/class_db.h:477`）、`get_property_list`（`:463`）
   - 服务端 WebSocket：`WebSocketPeer::accept_stream(Ref<StreamPeer>)`（`modules/websocket/websocket_peer.h:84`）+ `TCPServer::listen/take_connection`（`core/io/tcp_server.h:44,46`）
   - 撤销事务：`EditorUndoRedoManager::create_action/add_do_methodp/commit_action`（`editor/editor_undo_redo_manager.h`）
   - 编辑器插件注册：`EditorPlugins::add_by_type<T>()` + `EditorNode::add_init_callback()`（范本 `modules/gltf/register_types.cpp:151,160`）

## 7. 已踩过的坑

七十六个条目，每条都真实发生过一次，**别再踩**。全文在 [docs/16-gotchas.md](docs/16-gotchas.md)，
编号沿用 §7.x（代码注释与测试里有大量 `AGENTS §7.20` 这样的引用，重编号会让它们全部失效）。

改代码前扫一眼这张表，碰到相关的再去读那一条的过程。

| # | 一句话 |
|---|---|
| 7.1 | Godot 的 JSON 解析器把所有数字变成 FLOAT → 解码后必须递归归一化 |
| 7.2 | `#include "dispatch/x.h"` 要自己 `Prepend(CPPPATH=["#modules/agenthost"])`，且在 `add_source_files` 之前 |
| 7.3 | 引擎进程没杀干净 → 链接"拒绝访问"，被 SCons 掩盖成 `AttributeError`；`.console.exe` 会派生子进程，`taskkill /T` 才算清 |
| 7.4 | 单 TU 验证的 `cl` 命令：`/utf-8` 与 `/I D:\godot-master\godot-master\platform\windows` 都不可省 |
| 7.5 | 4.8 API 差异表（`Array::make` 不存在、`callable_mp.h`、`ObjectDB::get_instance`…） |
| 7.6 | 握手状态归 dispatch（`peer_handshaked`），不归 io 猜 |
| 7.7 | 契约里的值会被生成器当真（`wire = "2.0"` 事故） |
| 7.8 | `dry_run` / `timeout_ms` / `confirm` 在 `tools.call` 层，不在工具 `args` 里 |
| 7.9 | headless 编辑器启动时没有打开场景，先 `editor.scene.open` |
| 7.10 | 路径必须是逻辑路径（`/root/Main/Box`），不能带 `@EditorNode@NNNN` |
| 7.11 | "撤销服务可用"不能缓存成 bool，要注入问询函数 |
| 7.12 | `Variant` 类型比对严格，JSON 没有 Vector3 → 按 §3.3.2 表转换 |
| 7.13 | `Array::clear()` 不触发写时复制：返回值活得比函数久就必须 `duplicate()` |
| 7.14 | 单 TU 脚本别硬编码 `cl.exe` 版本目录，且必须 `/DTHREADS_ENABLED`；`TU_EXIT=99` 是工具链坏 |
| 7.15 | 控制台代码页 936：脚本打印 `⊇ » µ` 会崩，入口脚本统一 `reconfigure(encoding="utf-8")` |
| 7.16 | IO 线程默认开：基准脚本两档都要**显式**传参，验证只能读引擎自报 |
| 7.17 | `timeout_ms` 不抢占，只事后判定；工具内部没有检查点 |
| 7.18 | 规格里的工具必须真机 `tools.list` 可见，否则是挂着的假条目 |
| 7.19 | 往 `.gitignore` 追加前确认上一行有换行（否则两条规则一起失效） |
| 7.20 | 界面类工具：动作按控件走（命令面板→按钮→菜单项→注入），结果必须读回来验 |
| 7.21 | `vformat` 没有 `va_list` 重载 → 格式化 `Logger` 输出必须自己 `vsnprintf` + `va_copy` |
| 7.22 | 源码里的中文字面量按 Latin-1 解码 → 一律 `String::utf8(...)`，含 `_err_runtime` 的 fix 文案 |
| 7.23 | 探针起引擎：`stdout=PIPE` 会阻塞引擎（64KB 管道缓冲），通知还要合并 `rpc.notifications` |
| 7.24 | `handle` 类型参数不能做区间检查（`ParamSpec` 初值 0 会误杀一切句柄） |
| 7.25 | 需要"补一个参数"时别用 `confirmation_required`：缺的是参数不是签字，用 `precondition_failed` |
| 7.26 | `tools.call` 的层参数（`dry_run`/`timeout_ms`/`confirm`）写进工具 `args` 就会打架 |
| 7.27 | 探针跑 `editor/save_scene` 会把测试夹具重写掉（注释全丢），验保存要用临时场景 |
| 7.28 | `_err_runtime` 必须有 `const char*` 重载，否则所有 fix 文案都是 `åªæ¥å` |
| 7.29 | 位移小于 2 px 的"拖拽"会被引擎当成点击；判定要放在 dry_run 分叉**之前** |
| 7.30 | headless 的 3D 视口只有 279×73 且默认屏幕坐标系；坐标类工具必须显式 `coordinate_space="viewport"` |
| 7.31 | 事件计划里的坐标是 `Array`，`Vector2(plan[key])` 会静默给 (0,0)——读取点一律走 `_read_v2` |
| 7.32 | 接真模型时非流式会丢 `tool_calls`（回包 `completion_tokens=0`），必须 `stream: true` |
| 7.31 | 确认门校验失败会立刻删票，"同票再试一次"只会拿到 `unknown` |
| 7.32 | 参数表加了项，`ToolDef` 的个数常量没改 → 真机报"未知参数"（编译不报） |
| 7.33 | 被 `editor_ui_internal.h` include 的头不能自己开命名空间；`tools/builtin` 直接子项上限 15 |
| 7.34 | `engine.shutting_down` 只有引擎自己正常退出才发（`taskkill`/`file_quit` 测不到）；`engine.ready` 只发一次的机会留给**第一个订阅者** |
| 7.36 | Python 源码里中文句子夹 ASCII 双引号 = SyntaxError，用「」 |
| 7.44 | `HTTPClient::request()` 第二个参数只收**路径**；传整条 URL 回 `ERR_INVALID_PARAMETER`(31) |
| 7.45 | OpenAI `function.name` 转下划线不是双射（`editor_ui_selection_get` 反推成 `editor.ui.*`）→ 留正映射表 |
| 7.46 | `Remove-Item -Recurse` 前必须确认目录**不是先前就存在**的；临时脚本一律写 `$env:TEMP` |
| 7.47 | `BaseButton` 没有 `get_text()`——先 `Object::cast_to<Button>()`，取不到就退回 `get_name()` |
| 7.48 | `get_file_import_is_valid()` 对 `.tscn`/`.log` 也返回 true；判"可导入"要用 `ResourceFormatImporter::get_importer_by_file()` |
| 7.49 | headless 下 `EditorFileSystem` 不会扫到运行期新写的文件——要测导入路径，资源必须在夹具里预置 |
| 7.50 | "等条件成立"的轮询，条件只能建立在**本次动作之后**的事件上，否则检验的是历史（`_wait_for` 就这么假失败过） |
| 7.51 | 任务提示词与 system 规则冲突时模型服从 system 规则——判据红先检查我们是否下了矛盾指令 |
| 7.52 | 手写 `.tscn` 的 `parent` 是**相对场景根的路径**，写错不报错，只把节点挂平并改名成 `Level02#Level01` |
| 7.53 | `scene.tree.get` 的 filter：起点自身也参与匹配，`name_contains` 大小写不敏感；被 `truncated` 的数量断言等于没断言 |
| 7.54 | `scene.node.get` 默认只回非默认值——要和默认值比大小的回读，一律显式 `include_defaults: true` |
| 7.55 | 工具自造确认令牌 = 与 dispatcher 互锁：`args.confirm` 恒空、缺 `confirm_request` 变 `-32603`、私令与签发令牌永不相等 → 覆盖写/批量删 100% 走不通。确认门只有一个权威 = dispatcher，工具只读 `ctx.confirmed` |
| 7.56 | 信封参数（`dry_run`/`confirm`/`timeout_ms`）塞进工具 `args` 一律 `-32602`；`args` 里只有 ParamSpec 声明过的键 |
| 7.57 | `ClassDB::instantiate` 出的 RefCounted 带初始引用（refcount=1）：只 `acquire` 记号不接管 = 永久泄漏；`acquire_owned` 用 `Ref(T*)` 消费初始引用保活，条目回收即释放 |
| 7.58 | 创建了材质 ≠ 挂得上去：`scene.node.set` 的 `coerce_to_type` 无 OBJECT 分支，资源句柄赋给 `material_override` 必 `-32602`——**已修复**：OBJECT 收值单独走 `HandleTable` 解析 + `PROPERTY_HINT_RESOURCE_TYPE` 逐个 `is_class()` 校验（`scene_internal.h` 的 `_object_property_value`），`null`/`0` 清空，不兼容回 `-32602` 带 `property`/`expected`/`got`；实例级属性读写此前已实现（`resource.get` 读 `get_property_list()`，支持 `properties` 白名单，最多 256 项；`resource.set` 按属性类型收敛并走确认门），旧文档误记为未覆盖，2026-11-30 已纠正 |
| 7.59 | `TOOLS_ENABLED` 是编译期开关、`--editor` 是运行期开关：游戏进程里 `EditorInterface` 单例**非空**，但它的转发全是 `EditorNode::get_singleton()->…` 裸解引用 → 判它非空完全无效，必须判 `Engine::is_editor_hint()` |
| 7.60 | 所有集成测试都带 `--editor`，于是游戏模式从没被跑过（模块在真游戏进程里必崩也没人发现）。新的 `run_engine.py --tests game` 刻意不带 `--editor`，也刻意不进 `all`（启动档不同） |
| 7.61 | float 参数类型在 C++ 侧此前**完全没实现**：`validate_args()` 没有 float 分支（落到未知类型，ERR_PRINT 且不校验），`_json_type_of()` 把 float 报成 `"string"`，schema 只给 int 输出 `min`/`max`。补法是 `coerce_double()`（INT→double、FLOAT 拒 NaN/±Inf）+ `float → "number"` + 范围守卫 `int \|\| float`；float 与 int 的收敛规则不能互借（float 收 1.5、int 拒 2.5） |
| 7.62 | `Input::action_press()` 只改动作状态、**不伪造 InputEvent**（headless 可用），所以游戏脚本必须在 `_process` 里轮询 `Input.is_action_pressed()`，`_input()` 收不到；`Engine::set_freeze_time_scale(true)` 不调 `_update_time_scale`，但 `get_time_scale()`/`get_effective_time_scale()` 直接判 `freeze_time_scale` 返回 0，要另加 `is_frozen_time_scale()` 才能区分"冻结"与"缩放=0"。冻结的真机判据是 **elapsed 完全不变而 frame_count 继续涨** |
| 7.63 | 目录 README 的头部块**只认冒号，不认等号**：`tools/check-layout.py:39` 的 `FIELD_RE` 只匹配 `key: value`；写成 `path = "..."` 这种等号形式不会报错，只会**静默地一个字段都没解析到**，「头部块与 layout.toml 一致」于是空过。另外 `dir` 必须**单独一行**（路径由 layout.toml 给，不写进 README），`<!--` 与 `-->` 也各自独占一行。教训：写"能和配置对齐"的校验器时，解析不到任何字段必须报错，不能当成"没写字段"放过 |
| 7.64 | `tools.call` 的 `CallResult.value` 是**完整信封** `{ok,result,undo_seq,ms,dry_run}`，不是工具自己的 `result`。`tool_result_to_content` 早期又包一层，模型看到 `result.result.*`；截图检测读 `p_result["base64"]` 永远读不到 → 视觉静默失效（模型能靠 `scene.tree.get`+`fs.read` 猜出材质颜色，自述"看到了图"）。跨层传 Variant 先写清"这层收 payload 还是 envelope" |
| 7.65 | `ResourceLoader` 的 `CACHE_MODE_REUSE` **不按 mtime 失效**：命中 `ResourceCache` 就直接回旧资源（`resource_loader.cpp:800-810`）。patch 写盘成功、回读 sha256 也对，但紧接着 `test_run` 仍跑旧脚本。write-then-read/run 必须比对磁盘源文本，不一致就 `CACHE_MODE_IGNORE` 重载；判据是"读回来的行为变了"，不是"写调用返回成功" |
| 7.66 | 编辑器相机 `set_state` 只改期望值，要 `get_controller()->update_camera(0)` 才写 Camera3D；截图纹理读上一帧，只 `RenderingServer::draw()` 不够，要 `process_events()+Main::iteration()`×2 且**推帧在恢复相机之前**；截图源别用 `Node3DEditorViewport::get_viewport_node()`（另一个 SubViewport，纹理不更新），用 `EditorInterface::get_editor_viewport_3d(0)` |
| 7.67 | `Color::to_html(true)` 不带 `#`，与契约里的 `#rrggbbaa` 差一个字符：契约写进文档就要有按文档取值的断言 |
| 7.68 | 任务队列的 `submit()` 是"每次调用记一片"，表达不了"一帧只记一次"；`runtime.step` 用 `submit_frames` + 帧门控，判据要同时看首条 done=0、单调、frame_count 真涨 |
| 7.69 | `ResourceLoader` 缓存只存弱引用：按 path 打开的资源必须用工具内强引用缓存保活，否则 `Ref` 一析构就悬空；即使保到函数末尾，下次 load 仍是新副本，`set` 改副本、`get` 读旧值 |
| 7.70 | `HashMap::get(key)` 对不存在的键是 `ERR_PRINT` + 崩溃，不是返回空；查键先 `getptr()` 判空或 `has()` 守卫 |
| 7.71 | `editor.undo(agent_only=true)` 只认 `[agent] ` 前缀：新写工具只要 `undo=true` 就要套 `_agent_action()`，否则撤销撤不到且返回 precondition_failed |
| 7.72 | 工具里的静态强引用缓存在模块反初始化时必须清掉：静态析构晚于引擎析构，正常退出会从 0 变 0xC000013A；判据是 `--quit-after` 后 `ExitCode == 0`，`taskkill` 测不到 |
| 7.73 | 插件 `WebSocketPeer` 在 `STATE_CLOSED` 且 `state=="retry"` 时是重连前兆，不是失败；先处理 retry 再判失败 |
| 7.74 | headless 的位置参数不保证成为 edited scene；要撤销先显式 `editor.scene.open`，不要靠命令行最后一个参数 |
| 7.75 | `RpcError` 不是 `RuntimeError` 子类；收尾清理捕 `Exception`，否则 `nothing_to_undo` 会逃逸成整轮失败 |

## 8. 当前状态（改之前先看这里）

| 里程碑 | 状态 |
|---|---|
| 引擎模块（C++） | 构建通过；`bin\godot.windows.editor.x86_64.exe` 可用 |
| 工具面 | 规格 114 个，**全部已实现**（scene 28 / resource 16 / editor_ui 28 / runtime 6 / logs 2 / script 5 / animation 11 / tilemap+gridmap 6 / audio 9 / material 3；其中 13 个 T3 在危险档可见、`engine.classdb.call/set` 只在 full 档；runtime 的控制/注入/步进 4 个只在游戏进程 + 危险档可见） |
| 端到端 | `tests/integration/` 十四组真引擎：M1 331 / M3 143 / UI 122 / T3 138 / P1 96 / M4 79 / game 79 / runtime 64 / batch 81 / logs 39 / script 106 / P5 326 / lifecycle 20 / onboarding 18，全 0 失败（T3 / logs / script / onboarding 各 1 条已知 WARN，见下） |
| 单测 / 基准 | `tests/unit/run.py` 23 条纯 Python，秒级；`benchmarks/b1_idle.py` 空闲帧预算 p50 1 / p95 3 / max 55 µs，`b4_undo_cycle.py` 真 undo→redo 3 轮 6–8 ms/事务 |
| 上手 / 插件 | `tools/onboarding-check.py` 真机 18 PASS / 1 WARN / 约 8 s；`examples/plugin-prototype` 打印 `PLUGIN_PROBE_PASS`（能力位 4、工具 19、dry_run 未改状态） |
| 真模型（外部） | `llm_e2e.py` 九条任务连跑 9/9 通过（52 次工具调用，其中 4 次失败是任务故意设的障碍；确认门签字重试 1 次）；t8/t9 是负向能力（撞墙能不能自己绕、做不成会不会胡来），判据由脚本走 RPC 独立核对，不看模型自述。另有 `llm_bigscene.py` 用 400 兄弟节点 + 12 层深链压上下文与深度上限，3/3 通过 |
| 引擎内 LLM 循环 | `agent.llm.{config,start,state,cancel}` + 面板输入框；HTTP/SSE 用 `HTTPClient`+`TLSOptions`（零新增依赖），每帧推一步；真机跑通「在 Main 下建 Crate」三步，`scene.node.find` 独立核对；配置住 `EditorSettings` 的 `agenthost/llm/*`（api_key 明文，不进仓库）。**视觉闭环已通**：截图 `base64` 转 `image_url` 内容块（tool 消息只收文本，图片走随后 user 消息），模型看过即移除；P3 加 4 固定视角（`view=top/front/right/back`，截完恢复相机）、`save_to` 落 PNG、`vision_mode=auto|always|never` + 每步图片预算；`llm_vision.py` 14/14、auto `images_sent=1`、never `images_sent=0` |
| 控制面（Rust） | `cargo test --workspace --offline` 全绿 |
| 发布 | `tools/package.py` 产出 `dist/`（`--check` 八项全绿）；`tools/rebase-check.py` 的 local 与 clone 两种模式都演练过上游 rebase |
| 事件流 | 9 条事件全部有采集源（`agent.subscribe` 的 `unavailable` 正常为空）；`task.*` 由 `event/TaskQueue` 帧切片队列产生，生产者是 `resource.reimport` 的 `async=true`、`resource.reimport_all`（上限 8 任务 / 每帧 2 ms）与 `runtime.step`（帧门控，一帧只记一次） |
| 游戏模式 | 不带 `--editor` 起真游戏进程：**不崩**（2026-11-18 前是 0xC0000005），`hello.mode="game"`、`editor.*` 能力位工具全隐藏（只读 25 / 写档 49 个后端工具，含 runtime 的三个读侧工具与 logs 的两个只读工具）、依赖撤销栈的写工具自动降级、确认门照旧生效。回归 `run_engine.py --tests game`（game 79 条） |
| 危险档 | `--agent-allow-danger` → 24 能力位 / 102 工具（只读 7/33、写档 16/90；编辑器进程里比写档多出的 12 个，runtime 控制/注入/步进 4 个只在游戏进程出现）；`engine.reflect.create` 刻意分级进危险档（仅实例化不执行方法，见 docs/07 §1）；风险分级与确认门见 docs/07 §6、docs/14 §4.2 |

**判断"有哪些工具"只认两处**：`specs/tools/*.toml`（定过规格的）与真机 `tools.list`（当前可达的）。
两者数目不同是正常的（T3 危险工具需要危险档）。

**上表那 4 条已知 WARN 的原因**（是 WARN 不是失败，但别当成"已验证"）：

- T3：headless 没有 gizmo，`gizmo_drag` 无法验证，只断言工具在场；
- logs：日志里没有 ERROR 行时 `level="error"` 的过滤结果为空，该断言**空过**；
- script：超预算执行只如实回报耗时，工具**不掐断**已经开始的脚本（`timeout_ms` 只在开始前校验）；
- onboarding：headless 没有渲染输出，截图回 `-32011`，真窗口下才会返回 base64。
