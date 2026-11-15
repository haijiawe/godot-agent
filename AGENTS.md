# AGENTS.md — agent 工作入口

> 给 AI agent 读的唯一入口。人请读 [README.md](README.md)。
> 本文件是**硬规则**，不是建议。与其它文档冲突时，以本文件为准。

---

## 0. 三十秒定向

你要在 **Godot 4.8 引擎** 里做 **agent 的工具能力**。性能优先。

```
engine/godot/            ← 上游 Godot 源码。本机实测是 junction 指向 D:\Godot 的真实检出，
                           钉住 commit。除 patches 外【禁止手改】
engine/modules/agenthost/← 我们写的 C++ 引擎内模块，编译进引擎。这里是主战场
control-plane/           ← Rust 侧车：MCP server / LLM 编排 / 策略。独立进程
docs/                    ← 设计文档，编号 00–14，INDEX.md 是地图
specs/                   ← 机器可读契约（toml）。改行为必须同步改这里
tools/                   ← 校验与生成脚本（Python，无第三方依赖）
tests/                   ← 端到端测试（纯标准库 Python + 真引擎）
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
   `agenthost` 里不许出现 MCP 概念、不许出现 LLM 调用、不许读环境变量里的 API key。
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

# 引擎。必须在 D:\Godot 里跑（那是真实的 Godot 检出，本仓库用 junction 接进去）
cd D:\Godot
python -m SCons platform=windows target=editor accesskit=no d3d12=no -j14
```

三个参数不是可选的：`accesskit=no`（本机缺 accesskit 依赖，否则 configure 阶段直接报错）、
`d3d12=no`（缺 d3d12 SDK）、`-j14` 而不是 `-j20`（每个 cl.exe 实例约 1.2–1.8GB，
20 并发在 32GB 上会抖动；实测 14 并发全量 12.5 分钟、增量 40 秒）。

**构建前必须杀掉残留引擎进程**，否则链接失败 `拒绝访问` 会被 SCons 掩盖成假错误：

```powershell
Get-Process godot.windows.editor* -ErrorAction SilentlyContinue | Stop-Process -Force
```

构建日志**写到仓库外**（`$env:TEMP`），仓库内出现 `*.log` 视为违规。

```powershell
# 控制面
cd D:\GodotAgent\control-plane
cargo test --workspace --offline   # 当前：153 passed（protocol 12 + schema 18 + client 56 + mcp 45+2 + 其它）
cargo clippy --all-targets
```

端到端（真引擎 + 真 WebSocket）：

```powershell
# 一次跑完：起引擎 → 握手 → 读场景 → 收尸（CI 用这条）
python D:\GodotAgent\tests\integration\run_engine.py `
  --exe D:\Godot\bin\godot.windows.editor.x86_64.console.exe --port 4141
# 写操作 + 撤销那条链路（必须带 --agent-write，否则写工具在 tools.list 里根本不出现）
python D:\GodotAgent\tests\integration\run_engine.py `
  --exe D:\Godot\bin\godot.windows.editor.x86_64.console.exe --port 4141 --agent-write
# 不需要引擎的回归网（假服务端，秒级，改断言时跑这个）
python D:\GodotAgent\tests\integration\test_m1.py --self-test
python D:\GodotAgent\tests\integration\test_m3.py --self-test
```

手工起引擎调试时注意：`--agent-write` 开写档（默认只读）；收尸必须
`taskkill /PID <pid> /T /F`——`.console.exe` 会派生真正的 `.exe` 子进程，
只杀包装进程会让端口一直被占、`bin\*.exe` 一直被锁（下一条 scons 就报"拒绝访问"）。

环境（实测值）：Windows / MSVC 19.51.36263（`D:\Visual Studio\VC\Tools\MSVC\14.51.36231`）/
Python 3.14.5（`C:\Users\Administrator\AppData\Local\Python\pythoncore-3.14-64\python.exe`；
注意本机 `py -3.12` 指向的 uv 解释器是僵尸条目、路径不存在）/ SCons 4.11.1（Godot 要求 ≥4.4）/
rustc 1.96.0（`D:\Rust\.cargo\bin`）。机器：i5-14600KF 20 线程 / 32GB。

## 4. 常见任务该改哪里

| 任务 | 改这里 | 别忘了 |
|---|---|---|
| 加一个工具 | `engine/modules/agenthost/tools/` | 注册到 registry + specs/tools/*.toml + docs/06 |
| 改协议字段 | `engine/modules/agenthost/protocol/` | docs/05 + specs/protocol.toml + golden test |
| 加能力位 | `specs/capabilities.toml` | docs/07 + 两端的枚举 |
| 改性能热点 | 先跑 `benchmarks/` 拿数 | docs/08 的预算表要更新 |
| 修引擎自身 bug | `engine/patches/` | patch + 同名 `.md`（30 行内）+ 一条 ADR；来源问题记在 `.md` 里 |
| 加控制面能力 | `control-plane/src/` | 不许改引擎侧接口来迁就它 |

## 5. 不许做的事

- ❌ 在 `engine/godot/` 里直接改文件（用 patch）
- ❌ 把 LLM/HTTP/密钥逻辑写进 `agenthost`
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

## 7. 已踩过的坑（每条都真实发生过，别再踩）

### 7.1 Godot 的 JSON 解析器把所有数字变成 FLOAT

`core/io/json.cpp:391-396` 一律 `double number = String::to_float(...)`，
`:448-449` 直接 `r_value = r_token.value`，**全程没有整数判断**。
所以 `"id": 1` 到服务端是 `Variant::FLOAT 1.0`，`"depth": 2` 同理。

后果：任何"必须是整数"的校验（JSON-RPC 的 `id`、工具参数里的 `depth/limit/timeout_ms/handle`）
都会把合法请求拒掉，而且**报错信息看起来像客户端发错了**（我们曾因此报 `-32600 id 必须是整数或字符串`）。

正解：在解码后、分类前做一次递归归一化——浮点且 `d == Math::round(d)` 且 `|d| <= 2^53`
才转成 INT（`io/rpc_codec.cpp` 的 `_normalize_json_numbers`）。`1.5` 仍是浮点，`1.0` 变整数。

### 7.2 `#include "dispatch/x.h"` 必须自己加 CPPPATH

`SConstruct:482` 的 `env.Prepend(CPPPATH=[path, dirname(path)])` **只对 `custom_modules` 生效**，
内置的 `modules/<name>` 不会自动把自己的目录放进 include path（`modules/SCsub:33-38` 只做
`SConscript(base_path + "/SCsub")`）。上游模块因此一律写同目录相对 include（`#include "jsonrpc.h"`）。

我们有 dispatch/io/handle/tools 多级目录，逐级 `../` 会随目录加深而崩，所以在 `SCsub` 里显式写
`env_agenthost.Prepend(CPPPATH=["#modules/agenthost"])`，且**必须放在任何 `add_source_files` 之前**
（builder 在那一刻就按当时的 env 建好了，之后再改对模块源码不生效）。

### 7.3 引擎进程在跑时链接必然失败，且报错被掩盖

症状：`scons: *** [bin\godot.windows.editor.x86_64.exe] 拒绝访问。`
之后 SCons 自己抛 `AttributeError: 'list' object has no attribute 'path'`
（来自 `methods.py:955` 的 `purge_flaky_files`）。
**那个 AttributeError 永远是链接失败的伪装，真因要往上找"拒绝访问"。**

另一个更危险的变体：`.console.exe` 会**再派生**真正的 `godot.windows.editor.x86_64.exe`，
只 kill 包装进程 PID 的话子进程还活着——它既锁住 exe，又继续占着端口，
于是下一次测试连到的其实是**旧二进制**，你会得到一个完全错误的结论。
正解：`taskkill /PID <pid> /T /F`（杀整棵树），或按进程名全清，并轮询到真的消失。

### 7.4 单 TU 验证的 cl 命令（`scons -n` 不给展开后的命令行）

`scons -n` 与 `--debug=presub` 都只打印 `${TEMPFILE("$CXX ...")}` 模板，看不到真实参数。
手工验证一个 TU：

```powershell
cmd /c "call `"D:\Visual Studio\VC\Auxiliary\Build\vcvars64.bat`" >nul 2>&1 && cl /c /nologo ^
  /std:c++17 /Zc:__cplusplus /EHsc /utf-8 /bigobj /W3 ^
  /DWINDOWS_ENABLED /DWASAPI_ENABLED /DWINMIDI_ENABLED /DTYPED_METHOD_BIND ^
  /DWIN32 /DWINVER=0x0A00 /D_WIN32_WINNT=0x0A00 /DNOMINMAX /D_WIN64 ^
  /DTOOLS_ENABLED /DDEBUG_ENABLED ^
  /I D:\Godot /I D:\Godot\modules /I D:\Godot\modules\agenthost /I D:\Godot\platform\windows ^
  <文件.cpp> /Fo%TEMP%\tu\"
```

`/utf-8` 不可省：本机代码页 936(GBK)，MSVC 会把无 BOM 的 UTF-8 中文按 GBK 解释，
GBK 双字节会吞掉后面的 `"` → `warning C4819` + `error C2001: 字符串字面量中的换行符`。
Godot 自己的构建也加了（`platform/windows/detect.py:390`）。

`/I D:\Godot\platform\windows` 也不可省，否则 `core/typedefs.h:46` 找不到 `platform_config.h`。

### 7.5 以 4.8 为准的 API 差异（写错就编不过）

| 想用 | 4.8 的真实情况 |
|---|---|
| `Array::make(...)` | **不存在**（`core/variant/array.h` 只有 `create_read_only()`）→ `push_back` |
| `callable_method_pointer.h` | 不存在 → `core/object/callable_mp.h` |
| `Object::get_instance(ObjectID)` | 在 `core/object/object.h:916` 是 **`ObjectDB::get_instance`** |
| `SceneTree::get_root()` | 返回 `RequiredResult<Window>`（`scene/main/scene_tree.h:308`），靠隐式转换 |
| `Vector::size()` | 返回 **int64_t**，`const int n = v.size()` 在 /W3 报 C4244 |
| `LocalVector::sort_custom<C>()` | 是模板参数，**不接受 lambda 实参** |
| `ED_SHORTCUT` | 4.8 里**已不是宏**（`editor/settings/editor_settings.h:225` 注释 `//not a macro any longer`） |
| `WebSocketPeer` 服务端 | 有 `accept_stream()`（`modules/websocket/websocket_peer.h:84`），**不存在** `websocket_server.h` |

### 7.6 握手状态不能归传输层

`io` 层无法判断"这条连接算不算握手成功"——那取决于 `agent.hello` 的**业务结果**
（版本对不对、能力位给了没）。所以 `RpcHandler` 有一个 `peer_handshaked(int)` 虚函数，
由 dispatch 回答。曾在 io 里用 `response.has("result")` 猜，结果 dispatch 走快路径自己回包、
给 io 返回空 Dictionary，于是 `handshaked` 永远 false，每条连接 5 秒后被 1008 踢掉。

### 7.7 契约里的值会被生成器当真

`specs/protocol.toml` 的 `wire = "json-rpc-2.0"` 曾被生成器当成帧里 `jsonrpc` 成员的**字面值**，
于是解码器把每条合法请求判成非法（`-32600 bad_jsonrpc`），我们自己的响应也带错版本号。
现在 `wire = "2.0"` 是协议值、`wire_label = "json-rpc-2.0"` 只用于人看。

### 7.8 `dry_run` 在 `tools.call` 这一层，不在工具自己的 args 里

`{"name":"x.y","args":{...},"dry_run":true}` 对。把它塞进 `args` 会回
`-32602 未知参数`——这不是 bug，是 `specs/protocol.toml` 的 `[params] unknown_param = "reject"`
在起作用（静默忽略未知参数会让 agent 以为自己传对了）。同理 `timeout_ms`。

### 7.9 headless 编辑器启动时**没有打开场景**

`scene.tree.get` 会回空数组，写工具全报"没有打开场景"。所有场景类测试第一步必须是
`tools.call editor.scene.open {"path":"res://main.tscn"}`，从返回里拿 `root_handle`。

### 7.10 节点路径必须是逻辑路径，不能回引擎真实路径

编辑器里当前场景的根挂在 `SubViewport` 下，`Node::get_path()` 给的是
`/root/@EditorNode@20502/.../@SubViewport@9892/Main/Box`，其中 `@EditorNode@20502` 是实例号，
**每次启动都不同**。契约（docs/06 §3.3.1）要求 `/root/Main/Box`。
凡是"把路径塞进返回 JSON"的地方都必须走 `scene_path()`；日志和错误消息里用真实路径无妨。

### 7.11 缓存"撤销服务可用"会永久失效

`EditorUndoRedoManager::get_singleton()` 在模块初始化（SCENE 级）时是 `nullptr`，
把 `is_available()` 的结果缓存成 bool，就永远 false → 写工具全部从 `tools.list` 消失
（表现是"写模式只有 15 个工具"）。正解是注入一个问询函数（`UndoAvailabilityFn`），
每次判断现问。`undo/undo_service.cpp:115` 的注释早就写了"不要缓存这个结果"。

### 7.12 `Variant` 类型比对很严格，JSON 里没有 Vector3

`scene.node.set` 直接 `obj->set(name, value)` 会因 `Dictionary` ≠ `Vector3` 报
`-32602 属性 "position" 需要 Vector3`。JSON 没有向量类型，所以必须按
docs/06 §3.3.2 的表做转换（`[x,y,z]` 或 `{x,y,z}` → `Vector3`）。否则 agent 连"把方块挪一下"
都做不到——这是最常改的属性。
教训：往 spec 里写字段前，先确认生成器拿它做什么。