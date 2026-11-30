# 16 已踩过的坑（§7.1 – §7.75，76 条）

> 编号**沿用 `AGENTS.md` 的 §7.x**，不要重新编号：代码注释、`tests/`、`README.md` 里已有大量
> `AGENTS §7.20`、`AGENTS §7.9` 这样的引用，改了编号它们全部失效。
>
> 这份文件原来整段长在 `AGENTS.md` 里，把入口文件撑到 345 行，违反
> [10-directory-rules.md](10-directory-rules.md) 自己定的「根 `AGENTS.md` ≤ 200 行」。拆出来的原则：
> **入口只留判据，过程细节放这里**。每条都真实发生过一次，不是假想。

## 7.1 Godot 的 JSON 解析器把所有数字变成 FLOAT

`core/io/json.cpp:391-396` 一律 `double number = String::to_float(...)`，
`:448-449` 直接 `r_value = r_token.value`，**全程没有整数判断**。
所以 `"id": 1` 到服务端是 `Variant::FLOAT 1.0`，`"depth": 2` 同理。

后果：任何"必须是整数"的校验（JSON-RPC 的 `id`、工具参数里的 `depth/limit/timeout_ms/handle`）
都会把合法请求拒掉，而且**报错信息看起来像客户端发错了**（我们曾因此报 `-32600 id 必须是整数或字符串`）。

正解：在解码后、分类前做一次递归归一化——浮点且 `d == Math::round(d)` 且 `|d| <= 2^53`
才转成 INT（`io/rpc_codec.cpp` 的 `_normalize_json_numbers`）。`1.5` 仍是浮点，`1.0` 变整数。

## 7.2 `#include "dispatch/x.h"` 必须自己加 CPPPATH

`SConstruct:482` 的 `env.Prepend(CPPPATH=[path, dirname(path)])` **只对 `custom_modules` 生效**，
内置的 `modules/<name>` 不会自动把自己的目录放进 include path（`modules/SCsub:33-38` 只做
`SConscript(base_path + "/SCsub")`）。上游模块因此一律写同目录相对 include（`#include "jsonrpc.h"`）。

我们有 dispatch/io/handle/tools 多级目录，逐级 `../` 会随目录加深而崩，所以在 `SCsub` 里显式写
`env_agenthost.Prepend(CPPPATH=["#modules/agenthost"])`，且**必须放在任何 `add_source_files` 之前**
（builder 在那一刻就按当时的 env 建好了，之后再改对模块源码不生效）。

## 7.3 引擎进程在跑时链接必然失败，且报错被掩盖

症状：`scons: *** [bin\godot.windows.editor.x86_64.exe] 拒绝访问。`
之后 SCons 自己抛 `AttributeError: 'list' object has no attribute 'path'`
（来自 `methods.py:955` 的 `purge_flaky_files`）。
**那个 AttributeError 永远是链接失败的伪装，真因要往上找"拒绝访问"。**

另一个更危险的变体：`.console.exe` 会**再派生**真正的 `godot.windows.editor.x86_64.exe`，
只 kill 包装进程 PID 的话子进程还活着——它既锁住 exe，又继续占着端口，
于是下一次测试连到的其实是**旧二进制**，你会得到一个完全错误的结论。
正解：`taskkill /PID <pid> /T /F`（杀整棵树），或按进程名全清，并轮询到真的消失。

## 7.4 单 TU 验证的 cl 命令（`scons -n` 不给展开后的命令行）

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

## 7.5 以 4.8 为准的 API 差异（写错就编不过）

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

## 7.6 握手状态不能归传输层

`io` 层无法判断"这条连接算不算握手成功"——那取决于 `agent.hello` 的**业务结果**
（版本对不对、能力位给了没）。所以 `RpcHandler` 有一个 `peer_handshaked(int)` 虚函数，
由 dispatch 回答。曾在 io 里用 `response.has("result")` 猜，结果 dispatch 走快路径自己回包、
给 io 返回空 Dictionary，于是 `handshaked` 永远 false，每条连接 5 秒后被 1008 踢掉。

## 7.7 契约里的值会被生成器当真

`specs/protocol.toml` 的 `wire = "json-rpc-2.0"` 曾被生成器当成帧里 `jsonrpc` 成员的**字面值**，
于是解码器把每条合法请求判成非法（`-32600 bad_jsonrpc`），我们自己的响应也带错版本号。
现在 `wire = "2.0"` 是协议值、`wire_label = "json-rpc-2.0"` 只用于人看。

## 7.8 `dry_run` 在 `tools.call` 这一层，不在工具自己的 args 里

`{"name":"x.y","args":{...},"dry_run":true}` 对。把它塞进 `args` 会回
`-32602 未知参数`——这不是 bug，是 `specs/protocol.toml` 的 `[params] unknown_param = "reject"`
在起作用（静默忽略未知参数会让 agent 以为自己传对了）。同理 `timeout_ms`、`confirm`。

## 7.9 headless 编辑器启动时**没有打开场景**

`scene.tree.get` 会回空数组，写工具全报"没有打开场景"。所有场景类测试第一步必须是
`tools.call editor.scene.open {"path":"res://main.tscn"}`，从返回里拿 `root_handle`。

## 7.10 节点路径必须是逻辑路径，不能回引擎真实路径

编辑器里当前场景的根挂在 `SubViewport` 下，`Node::get_path()` 给的是
`/root/@EditorNode@20502/.../@SubViewport@9892/Main/Box`，其中 `@EditorNode@20502` 是实例号，
**每次启动都不同**。契约（[06-tool-surface.md](06-tool-surface.md) §3.3.1）要求 `/root/Main/Box`。
凡是"把路径塞进返回 JSON"的地方都必须走 `scene_path()`；日志和错误消息里用真实路径无妨。

## 7.11 缓存"撤销服务可用"会永久失效

`EditorUndoRedoManager::get_singleton()` 在模块初始化（SCENE 级）时是 `nullptr`，
把 `is_available()` 的结果缓存成 bool，就永远 false → 写工具全部从 `tools.list` 消失
（表现是"写模式只有 15 个工具"）。正解是注入一个问询函数（`UndoAvailabilityFn`），
每次判断现问。`undo/undo_service.cpp:115` 的注释早就写了"不要缓存这个结果"。

## 7.12 `Variant` 类型比对很严格，JSON 里没有 Vector3

`scene.node.set` 直接 `obj->set(name, value)` 会因 `Dictionary` ≠ `Vector3` 报
`-32602 属性 "position" 需要 Vector3`。JSON 没有向量类型，所以必须按
[06-tool-surface.md](06-tool-surface.md) §3.3.2 的表做转换（`[x,y,z]` 或 `{x,y,z}` → `Vector3`）。
否则 agent 连"把方块挪一下"都做不到——这是最常改的属性。

## 7.13 `Array::clear()` 不触发写时复制，交出去之前必须 `duplicate()`

`dry_run` 的计划里 `steps` 曾两次坏掉：一次变成整数 `5`，一次变成空数组 `[]`。
空数组那个根因是容器语义——`Array` 的 `clear()` 是**就地清空共享缓冲**，不触发写时复制。
计划对象"读一次就交出去"（`take()` 之后顺手 `clear()`），于是调用方拿到的 `steps`
和内部 `steps_` 是同一块缓冲，被 `clear()` 清空后序列化出来就是 `[]`。

修法：**交出去之前 `steps_.duplicate()`**。判据（不只属于 `dry_run`）：
**返回值的生命周期大于函数作用域时，容器必须复制或明确交出所有权。**
这也是 `step_count`（int，天然按值）必须与 `steps` 并存的原因。

## 7.14 单 TU 验证脚本不要硬编码 `cl.exe` 版本目录，且必须带 `THREADS_ENABLED`

两个都会造成"代码看着没错但结果全是假的"：

1. **不要硬编码版本目录**。本机 MSVC 从 `14.50.35717` 变成过 `14.51.36231`，
   硬编码后脚本对**任何文件**都退出码非 0，而日志里一条 `error C` 都没有
   （vcvars64 起的 cl 与硬编码的不是同一个）。让 `vcvars64.bat` 自己把 `cl` 放进 PATH，
   并且**前置自检**：`cl` 起不来就回 `TU_EXIT=99` + `TOOLCHAIN_BROKEN`，别静默。
2. **必须带 `/DTHREADS_ENABLED`**。`SConstruct` 在 `env["threads"]`（默认开）时定义它。
   漏掉之后，单 TU 编出来的是一份"无线程无锁"的引擎：`Thread::start()` 是空函数、
   `Mutex` 是空操作——**线程代码"编过了"纯属假象**。

`TU_EXIT` 三态：`0` 通过 / `1` 真编译错误 / `99` 工具链坏了（先修环境，别看代码）。

## 7.15 Windows 控制台是代码页 936，脚本输出非 GBK 字符会直接崩

`test_m3.py` 里有 `⊇`（U+2287）、`m3_helpers.py` 里有 `«»`、`bench_rtt.py` 里有 `µ`。
在代码页 936 的控制台上打印这些字符抛
`UnicodeEncodeError: 'gbk' codec can't encode character '\u2287'` 并让脚本以 1 退出——
**看起来像"测试失败"，其实是编码问题**（曾因此误报 M3 自测不通过）。

修法：每个可作为入口的脚本，在 `import sys` 后统一重配输出流：

```python
for _s in (sys.stdout, sys.stderr):
    try:
        _s.reconfigure(encoding="utf-8")
    except (AttributeError, OSError):
        pass
```

已加的入口：`test_m1.py`、`test_m3.py`、`test_ui.py`、`run_all.py`、`run_engine.py`、`bench_rtt.py`。
新建入口脚本照做；不要依赖调用者设 `PYTHONIOENCODING`。

## 7.16 IO 线程默认开，改默认值会让基准脚本静默失效

`--agent-io-thread` 自 2026-11-16 起默认开（实测 p50 6.977 → 1.993 ms），
`--agent-no-io-thread` 是退回每帧 pump 的逃生口。

两条连锁反应，忘掉任何一条都会得出错结论：

1. **基准脚本必须两档都显式传参**。翻默认值前，"off" 是靠"不加参数"表达的；
   翻完之后那样写会让两档都跑在 IO 线程上，对照表仍会显示差别（纯噪声）。
2. **验证开关是否生效，只能读引擎自报**：`agent.stats`（或 `engine.stats` 工具）
   的 `io.io_thread`，以及 `fastpath.served_by`（`"io_thread"` / `"main"`）。
   引擎默认不回显启动参数，日志里搜不到它既可能是"不认识"也可能"没打印"。

## 7.17 `timeout_ms` 不抢占，只事后判定

`timeout_ms` 只在**工具执行前/后**各查一次 deadline：执行前过了就回 `timeout`（`interrupted:true`），
执行后退回**不报成功**但也不谎称中断（`completed:true` + `interrupted:false`）。
工具内部没有检查点，所以"让 agent 中途停下"今天做不到；`$/cancel` 也只能摘掉队列里的请求。
想让某个耗时工具可中断，唯一正路是等任务队列，不要在每个工具里散写轮询代码。

## 7.18 规格里的工具必须"可达"，否则是挂着的假条目

`editor_ui.dialog.cancel` 一度把能力位写成危险位 `editor.ui.dialog`，而没有任何启动档授予危险位
→ 工具实现了、注册了，但**永远不出现在 `tools.list` 里**，规格里挂了一条做不到的条目。
判据：**每次新增/改动工具，都要用真机 `tools.list` 确认它在目标启动档里看得见**，
看不见就问自己"这是故意的吗"（T3 危险工具是故意的，其余多半是能力位写错了）。
能力位该放哪一组看动作的危险性，不看名字像不像：点"取消"永远是最保守的选择（`editor.ui.write`），
点"确定"可能覆盖文件/丢未保存内容（`editor.ui.dialog`，T3，需要危险档）。

## 7.19 往 `.gitignore` 追加内容前先确认上一行有换行

我给 `.gitignore` 追加 `dist/` 时没注意文件末尾没有换行，结果和上一行粘成了
`desktop.inidist/` —— 两个规则同时失效，而且 `git status` 一直干净得可疑（`dist/` 没被忽略
却被当成未跟踪目录这事儿在提交时会被 `git add -A` 吞进去）。
现在 `.gitignore` 末尾有换行、`dist/` 在第 39 行，`git check-ignore -v dist` 是这条规则的
唯一可信验证方式。

## 7.20 编辑器界面类工具：动作要"按控件"，结果要"读回来"

写 UX 工具时有两条容易一路错到底的经验：

1. **别用模拟按键当默认手段**。`ED_SHORTCUT` 只登记快捷键、`ED_SHORTCUT_AND_COMMAND` 才注册成命令，所以有一批键根本不在命令面板里（3D 工具模式五档、`spatial_editor/view_grid`）。正确阶梯是：命令面板 → 找到持有同一个 `Ref<Shortcut>` 的 `BaseButton` 发 `pressed` → 找到持有同一个 `Shortcut` 的 `PopupMenu` check 项 `activate_item(i)` → 最后才是 `push_input` 注入。前三级走"用户点那个控件"的同一段代码，headless 下可靠；第四级在 headless 下**实测无效**（注入成功但不生效）。匹配用 `Ref` 指针同一性，不要比名字。
2. **`applied` 必须拿真实状态验证，不能用"代码执行过"代替**。判断方式是写完重新读一次状态、逐项比对（浮点用 `Math::is_equal_approx`），不一致就 `applied: false` 并给一条"期望 A 实际 B"的 warning。走命令的那部分（例如网格开关）同样要命令后再读一次。`dry_run` 回包要是"**将会变成的样子**"而不是当前值，否则预演等于没做。

这两条都是踩过才写下的：`snap.set` 的 `applied` 曾经只特判一个键、其余无条件 `true`，`dry_run` 曾经直接回当前值；`tool_mode.set` 曾经因为键不在命令面板而恒报"命令不可用"。
## 7.21 `vformat` 没有 `va_list` 重载，格式化 `Logger` 输出必须自己 `vsnprintf`

`core` 里只有 `template <typename... VarArgs> String vformat(const String &, const VarArgs...)`
（`D:\Godot\core\variant\variant.h:922`，实现是 `p_text.sprintf(Span(args,...))`）。
所以把 `va_list` 当普通实参传给 `vformat` 不会报错——它只是把 `va_list` 当成**一个**
Variant 塞进格式化，结果是空串或乱码。症状极具误导性：`log` 事件条条都到，
但 `text` 全是空字符串。

正解是照抄上游 `RotatedFileLogger::logv`（`D:\Godot\core\io\logger.cpp:178-211`）：
512 字节栈缓冲 `vsnprintf`，`len >= 512` 时按返回值 `Memory::alloc_static(len+1)` 并用
`va_copy` 换一份重来，最后 `String::utf8(buf, len)`。只去掉尾部换行，
**不要 strip 前导空格**——上游 `"   at: func (file:line)"` 的三个空格是有意对齐。

## 7.22 源码里的中文字面量会按 Latin-1 解码成乱码

`String(const char *)` 走 Latin-1，不是 UTF-8。所以
`ERR_PRINT(vformat("agenthost: 工具 %s 的参数 %s 声明了未知类型", ...))` 打印出来是
`å·¥å·`。规则：**凡是把中文塞进 `String` 的地方一律写 `String::utf8("...")`**，
`vformat` 的第一实参也要包：`vformat(String::utf8("...%s"), x)`。

`protocol/errors.gen.h` 里的 `kErrorMessageXxx` 是 `const char*`，消费端用
`String::utf8(...)` 就安全（真机错误回包中文一直正常，已验证）。

## 7.23 Python 探针起引擎：`stdout=PIPE` 会让引擎连端口都起不来

启动日志超过管道缓冲（约 64 KB）后引擎阻塞在 `write` 上，表现成"引擎启动失败 /
端口没就绪"，把探针自己的 bug 伪装成引擎问题。必须
`stdout=open(<临时文件>, "wb")`。

同一类坑还有三个：

- **`JsonRpcClient.call()` 会吞掉等响应期间到达的通知**：它们进 `rpc.notifications`，
  不进你自己写的读帧循环。要统计事件必须两路合并。
- **`proc.terminate()` 别放在"返回连接"那个函数的 `finally` 里**：函数一返回引擎就被杀，
  后续调用全部 `ConnectionResetError`，看起来像服务端崩了。
- **`--quit-after 600` 在 headless 下只有约 4 秒**：帧率被
  `low_processor_mode_sleep_usec`（≈6.9 ms）限到约 145 fps。要测"正常退出"（走析构、
  发 `engine.shutting_down`）得给 3000 左右，且 **`taskkill` 收尸测不到析构**。

## 7.24 `handle` 类型参数不能做区间检查

`ParamSpec` 的 `min_value/max_value` 初值是 0，而句柄的合法范围由 `HandleTable`
运行期分配、spec 里写不出上界。若把 `handle` 与 `int` 合并做范围检查，任何句柄都会
撞上 `[0, 0]` 被拒，报"超出允许范围 [0, 0]"——那不是"句柄无效"，是"这个参数没法用"。

规则：`handle` 只拒负数，有效性（`unknown` / `stale`）由工具查 `HandleTable` 决定，
那才是唯一有权威的地方。

## 7.25 需要"补一个参数"时别用 `confirmation_required`

`-32012` 是"不可逆动作要用户签字"，dispatcher 收到它就必须拿到
`data.confirm_request` 才肯签 token；拿不到会判成工具实现错误（`-32603`）。
而"会弹模态对话框、需要调用方显式 `allow_risk`"缺的是**参数**不是签字，
应当回 `-32011 precondition_failed` + `data.fix`。

签了 token 反而绕过 `allow_risk` 的本意——等于让调用方自己签字放行一个
可能把编辑器卡住的动作。

## 7.26 `tools.call` 的层参数写进工具 `args` 就会打架

`dry_run` / `timeout_ms` / `confirm` / `name` / `args` 都归 `tools.call` 这一层
（`dispatch/dispatcher.cpp:1206-1250` 从 `p_params` 读 `dry_run`/`timeout_ms`，
`dispatcher_tools_call.cpp` 读 `confirm`），`args` 原样进 `registry_.validate_args()`。
工具 spec 里再声明一遍 `dry_run`，就会出现"外层给了、内层也给了"两套语义，
实测表现为内层 `dry_run` 被拒成未知参数、或者外层被内层覆盖。同一份契约抄 64 遍，
必然有一份写错。

## 7.27 探针跑 `editor/save_scene` 会把测试夹具改写掉

`tests/fixtures/main.tscn` 里那几行注释（场景树结构说明、`depth=2` 截断点在哪儿）
是给人和 agent 同时看的。让引擎执行一次真实的 `editor/save_scene`（例如验确认门时
带 token 重试 `command.run editor/save_scene`）之后，引擎会按自己的格式重写整个文件：
注释全丢，`[gd_scene format=3]` 变成带 `uid=` 的形式，每个 node 多出 `unique_id=`。

后果不是测试失败（结构没变），而是**这份夹具的说明性被悄悄削掉了**，下次有人改场景树
就不知道 `depth=2` 为什么必须截断。规则：验保存类命令用临时场景，别用共享夹具；
已经踩了就跑 `git checkout -- tests/fixtures/main.tscn` 复原。

## 7.28 `_err_runtime` 的 `const char*` 重载不能省，否则所有 fix 文案都是乱码

`editor_ui_internal.h` 的 `_err_runtime(const String &p_param, const String &p_fix)`
收 `String`，而几十个调用点传的是裸中文字面量 `"properties 只接受 {args, expect_screen}"`。
`String(const char*)` 按 Latin-1 解码 → 回包里是 `properties åªæ¥å ...`。

修法不是把几十处调用点全改成 `String::utf8`（改不干净，下次加调用点又漏），而是加一个重载
让类型系统去选：

```cpp
inline Dictionary _err_runtime(const String &p_param, const char *p_fix);  // 内部 String::utf8
```

规则：**凡是收文案的内联 helper，都该同时提供 `const char*` 重载**，这样调用点永远不必记得转码。

## 7.29 位移小于 2 px 的"拖拽"会被引擎当成点击

`viewport.drag` 的 from 与 to 差 1 px 时，引擎侧不会产生任何拖拽语义（3D 视口阈值在 4 px
上下），但工具照样回 `ok=true`——回包说"拖了"、场景一点没动。**谎报成功比报错更坏**。
现在 `travel < 2.0` 直接回 `-32602` + `data.min_travel` + 指路 `click_at`。
校验要放在 dry_run 与真执行**分叉之前**，否则 dry_run 会给出一个永远执行不了的方案。

## 7.30 headless 的 3D 视口只有 279×73，且默认是屏幕坐标系

`--headless` 下 `viewport.get` 回 `279×73`，不是你以为的 1280×720。坐标工具默认
`coordinate_space="screen"`（主窗口坐标，控件 `global_rect` 带偏移），所以拿视口内坐标
（比如 `[140,36]`）去点会被判越界。必须显式 `coordinate_space="viewport"`。

配套事实：真机 `command.list` 实测 80 条命令里 `editor/template_generator/generate`
在 headless 下会刷 `ED_GET_SHORTCUT with invalid shortcut` 的 ERROR（它依赖模板生成器
插件注册的快捷键），不影响命令本身。

## 7.31 确认门校验失败会**立刻删票**，所以"同票再试一次"永远拿不到 `args_changed`

`dispatcher_tools_call.cpp` 在 reason 判定失败时先 `pending_confirms_.erase(token)`，
再顺带签发一张新票。于是链路是：跨工具用票 → `tool_changed`（旧票已删）→ 拿同一张票
再试换参数 → 回 `unknown`，不是 `args_changed`。

测两种失效必须各用一张新票；客户端侧同理：**拿到 reason 就该用回包里那张新票，
不要复用刚被拒的那张**。

## 7.32 参数表加了新参数，`ToolDef` 里的**个数**也是一份要改的常量

`ToolDef` 结尾是 `{kXxxParams, N, &_tool_xxx}`。`kXxxParams` 加了一项而 `N` 没改时，
编译完全不报错，真机报的是 `[-32602] <工具名> 的 <参数名> 未知参数`——因为
`tool_registry.cpp` 的未知参数检查只遍历前 N 项，新参数落在窗口之外。
`resource.reimport` 加 `async` 时踩过（`1` 没改成 `2`）。

## 7.33 被 `editor_ui_internal.h` include 的头**不能自己开命名空间**

那个文件是在 `namespace agenthost { namespace editor_ui_detail {` **内部** include 的。
拆出去的头再写一次 `namespace editor_ui_detail {` 会变成
`agenthost::editor_ui_detail::agenthost::editor_ui_detail`，报的是
`error C3861: "_collect_windows" 找不到标识符`（名字在另一层命名空间里）。

另外 `tools/builtin/` 的直接子项有上限 15（`tools/check-layout.py` 规则 3，README 不计入），
拆头文件时**拆成两个就超标**——要拆就往一个文件里合并。

## 7.34 `event.shutting_down` 只能靠引擎自己正常退出才测得到

`taskkill` / `proc.terminate()` 不走 `AgentHost` 析构，所以发不出
`engine.shutting_down`，连接也不会被优雅关闭。测这条事件的唯一可靠姿势是
**另起一台一次性引擎**（临时工程目录 + 独立端口 + `--quit-after 3000`）让它到点自己退。
不要用 `editor_ui.command.run editor/file_quit`：headless 下那条命令退不掉引擎
（它走 `_run_action`，没有可靠落点），跑出来的失败是测试姿势错，不是实现错。

配套事实：`--quit-after` 的帧数在 headless 下按 ~145 fps 折算，`600` 只有 4 s
（起引擎就没时间订阅了），`3000` 约 20 s。

## 7.35 `engine.ready` 只发一次的机会是留给**第一个订阅者**的

`EventHub::notify_engine_ready()` 只有在"有 sink + 有订阅者"时才置
`engine_ready_sent_`，否则每帧都试。所以断言"ready 只发一次"必须**先订阅再等**；
反过来说，测试里晚订阅拿不到 ready 不是 bug。

## 7.36 Python 测试源码里中文句子中间夹 ASCII 双引号 = SyntaxError

写 `"不是"静默成功""` 这种句子，Python 直接把中文当普通字符切分，
报的是 `SyntaxError: invalid syntax`，光标位置让人以为是别的行。
中文引号要用「」。写完立刻 `python test_m4.py --self-test` 能三步内抓到，
不要等真机跑完才看。

## 7.37 事件计划里的坐标是 Array，`Vector2(plan["position"])` 恒为 (0, 0)

这是 2026-11-17 真窗口实测挖出来的**根因**，也是整个 T3 输入注入"看着发了、什么
都没动"的唯一原因。

事件计划的坐标由 `_v2_to_array()` 存成 `Array`（`[x, y]`，为了让 dry_run 能直接把
计划当 JSON 回给客户端）。读回来时原来写的是 `const Vector2 local =
p_plan["position"];` —— **Variant(Array) → Vector2 是非法转换**：不报错、不打印、
静默给 `(0, 0)`。于是每个合成事件的坐标都是原点，`Viewport::_gui_input_event` 的
`gui_find_control((0,0))` 找到的是窗口左上角那个控件，3D 视口一次都没收到事件。

**症状的迷惑性**：回包一切正常（`ok=true`、`events_injected=10`），只是
`applied=false` / `handled=false`；headless 下"没有焦点所以没反应"长得一模一样，
于是这个 bug 藏了三个工具一整轮，还被写成了"已知边界"。

修法：新增 `_inp_plan_v2(plan, key)`，内部走已有的 `_read_v2()`（
`editor_ui_internal.h:193`，它同时吃 Array 与 Vector2），三处读回全换掉：
`_inp_build_event` 的 `local` / `global_pos`、`set_relative(...)`、`_inp_emit` 的
`target_global`。

**教训**：`Variant` 的隐式转换对"类型不对"是静默的。凡是"算出来的值绕一圈
（存进 Dictionary 再读出来）再用"，读取点必须走显式解析函数，不能用
`Vector2(v)` / `String(v)` 这类构造。

真窗口验证（单 Box 场景，`--agent-allow-danger`，viewport 1278×842）：
`click_at [60,270]` → `applied=true`、选中 `/root/Main/Box2`；
`drag [60,270]→[180,270] steps=8` → `applied=true handled=true`；
`box_select [4,4]→[1270,830]` → `applied=true`。

## 7.37b 模拟输入走 `push_input`，不要只 `emit_signal("gui_input")`

`Control::_call_gui_input()`（`scene/gui/control.cpp:2623-2637`）的顺序是
**先 emit 信号、再 `GDVIRTUAL_CALL`、最后调 `gui_input(p_event)` 虚函数**。
3D 视口的 `_sinput` 恰好挂在**信号**上（`node_3d_editor_viewport.cpp:6963` 的
`surface->connect(SceneStringName(gui_input), ...)`），所以只发信号其实能到
`_sinput`；但走到视口层（`Viewport::_gui_input_event` → `_gui_call_input`）才是
真实点击的完整语义：它按坐标 `gui_find_control` 找鼠标下的控件、把坐标换成控件
局部（`viewport.cpp:1983`）、并替我们维护按下/释放的 `gui.mouse_focus` 配对。

所以最终实现是 `viewport->push_input(event, true)`（`in_local_coords=true`，坐标
即 `Control::get_global_rect()` 所在的坐标系，也就是计划里的 `global_position`）。
`_sinput` 收到的 `get_position()` 是 surface 局部坐标（= global − rect.position）。

**注意**：`surface` 是 `memnew(Control)` 后 `add_child` 到 **Node3DEditorViewport**
（`node_3d_editor_viewport.cpp:6950/6960`），不在那个 `SubViewport` 里（后者
`set_disable_input(true)`，:6947）——所以 `surface->get_viewport()` 拿到的是编辑器
主窗口 `Window`，注入目标是它。

## 7.38 `RichTextLabel` 的跟随滚动是 `set_scroll_follow(bool)`

不是 `set_scroll_following`，也没有 `set_follow_scroll`。`set_selection_enabled(bool)`
存在，可以让用户手动选文本复制。

## 7.39 `DisplayServer` 的头文件是 `servers/display/display_server.h`

`servers/display_server.h` 不存在（4.8）。同理 `callable_mp` 要显式
`#include "core/object/callable_mp.h"`。

## 7.40 `JsonRpcClient` 对错误响应**抛异常**，不返回 `ok=false`

`ws_client.JsonRpcClient.call()` 遇到 JSON-RPC 错误会抛 `RpcError`
（带 `code`/`message`/`data`）。探针里要模拟"故意失败一次"的调用，必须
`except RpcError`，否则整段探针在第一个错误调用就崩，看起来像引擎挂了。

## 7.41 真窗口截图：按 pid 找不到窗口，抢焦点还会被别的窗口盖住

`.console.exe` 是启动器，真正的窗口属于它的子进程 → 按 pid 找不到。
要按**窗口标题子串**用 `EnumWindows` 找。

更麻烦的是抢焦点：`SetForegroundWindow` 之后如果在 Python 里 `sleep` 再截图，
中间可能被别的窗口抢走（实测被聊天窗整块盖住）。可靠做法是把
"最大化 → 置顶 → 置前 → sleep → CopyFromScreen" 全塞进**同一段 PowerShell**，
中间不经过 Python。

## 7.42 `scene.node.create` 的 `parent` 是整数句柄，不是路径

`{"parent": "/root/Main"}` → `-32602 parent 应为整数`。标准姿势：
`scene.node.find {"path": "/root/Main"}` 拿 `result.matches[0].handle`，
再用 `{"parent": handle, "type": "Node3D", "name": "..."}`。

另外：端口一就绪不等于编辑器就绪（文件系统还在扫），此时 `scene.node.find`
会回 `not_found`。探针要**重试到成功**，否则会得到"偶发失败"的假象。

## 7.43 OpenAI 兼容中继的非流式路径会吞掉 `tool_calls`

给真模型接工具面时踩到的：`/v1/chat/completions` 带 `tools` 但**不流式**，
回包是 `finish_reason: ""`、`completion_tokens: 0` 的「假空回复」——不是模型没输出，
是中继把 `tool_calls` 丢了。同一份请求加 `stream: true`，`tool_calls` 就以 delta
的形式正常分片返回（首片带 `id`/`name`，后续片只在 `arguments` 上追加字符串，
要按 `index` 拼）。Anthropic Messages 路径同样症状（`content` 是空的 text 块），
所以真模型验收脚本 `tests/integration/llm_e2e.py` 一律强制流式。

排查提示：如果「模型不回工具调用」，先看 `usage.completion_tokens` 是不是 0——
是 0 就是传输层丢的，不用去调 prompt。

## 7.44 `HTTPClient::request()` 的第二个参数只接受**路径**，传整条 URL 会失败

在模块里发 HTTPS（引擎内 LLM 循环）时踩到的。`connect_to_host(host, port, tls)` 已经
指定了主机，`request(method, url, headers, body, len)` 的 `url` 只该是被请求的路径。
传整条 `https://host/v1/chat/completions` 会被 `_check_request_url()` 拒掉：

```
ERROR: Condition "!_check_request_url(p_method, p_url)" is true. Returning: ERR_INVALID_PARAMETER
   at: HTTPClientTCP::request (core\io\http_client_tcp.cpp:155)
```

我们上游的错误是 `发送请求失败（错误码 31）`（`ERR_INVALID_PARAMETER`），
和网络不通、证书错的表现完全不同——**先看错误码再看网络**。
修法：URL 解析时把 path 单独存一份（`llm_stream.cpp` 的 `_parse_url` + 成员
`request_path`），`request()` 只用它。对照：`HTTPRequest` 那种高级封装吃整条 URL，
它内部会替你拆——直接驱动 `HTTPClient` 时没有这层。

## 7.45 OpenAI 的 `function.name` 转下划线后，反推回工具名会撞 `editor_ui` 前缀

引擎工具名是点分的（`editor_ui.selection.get`），OpenAI 只允许 `[a-zA-Z0-9_-]`，
所以发出去时 `replace(".", "_")`。**回程不能反向 replace**：`editor_ui_selection_get`
反推成 `editor.ui.selection.get` 是个不存在的工具，真机回 `[-32005] 工具在当前会话不可见`
——看起来像能力位没给，实际是名字错了。工具名里本来就有下划线（`editor_ui`），
这种映射不是双射。

修法：发工具表时顺手记 `HashMap<String, String> llm_fn_map_`（下划线名 → 点分真名），
执行时先查表、查不到再退回字符串反推。规则写在 `dispatcher.cpp` 的
`_fn_name()` 旁边：**凡是"编码过的名字要还原"，都必须留一份正映射**。

## 7.46 删除前先确认目标不是**先前就存在**的目录

`Remove-Item -LiteralPath 'D:\Users' -Recurse -Force` 之前我没有先看它是否存在过。
真相是 `D:\Users` 早就存在（百度网盘把 `%APPDATA%` 的影子放在那里），
我把它当成了自己刚造出来的垃圾目录，删到被占用文件（`YunShellCommand64.dll`）挡住
才停下。教训两层：

1. **临时脚本一律写 `$env:TEMP`**。我用绝对路径 `D:\…\Temp\x.py` 时，`write` 工具会
   替父目录建树——于是凭空多出一棵 `D:\Users\Administrator\…`，才有了后面这一出。
2. **`Remove-Item -Recurse` 前必须 `Test-Path` + 看修改时间 + 看里面有没有不属于本次
   工作的东西**。删除是这套流程里唯一不可撤销的操作，宁可多问一句。

## 7.47 `BaseButton` 上没有 `get_text()`

想给一个「按钮」取显示文字时很自然会写 `button->get_text()`——那是 `Button` 的接口，
`BaseButton` 没有。工具里能拿到的是 `BaseButton *`（`Dialog` 的按钮、自定义控件的按钮都是），
写 `get_text()` 直接 `error C2039`。

正确做法是**先 `Object::cast_to<Button>()`，成功才取文字，否则退回 `get_name()`**。
顺带一个相关事实：`BaseButton` 的"按下"是 `pressed` 信号，`emit_signal(SNAME("pressed"))`
等价于用户点它——不需要合成鼠标事件（合成事件还得知道屏幕坐标，而停靠面板位置随布局变）。

## 7.48 `get_file_import_is_valid()` 对 `.tscn`/`.log` 也返回 true

想做"列出全部可导入资源"时，最容易想到的判据是
`EditorFileSystem::get_file_import_is_valid()`。它不是这个意思：那个字段表示"导入结果有效"，
而 `editor_file_system.cpp:1315` / `:1535` 写的是

```cpp
fi->import_valid = (fi->type == "TextFile" || fi->type == "OtherFile") ? true : ResourceLoader::is_import_valid(path);
```

——不需要导入的文本/其它文件**一律算有效**。实测一个空工程收集到的是
`res://main.tscn` 和 `res://engine.log`，重导入它们毫无意义。

另一个看起来更对的判据也不行：**"旁边有没有 `.import` 旁文件"**。那个文件只有导入过
一次之后才存在，于是刚写进工程的资源永远进不了列表——而这恰恰是最需要重导入的场景。

正解是问导入器注册表：
`ResourceFormatImporter::get_singleton()->get_importer_by_file(path).is_null()`
（`core/io/resource_importer.h`）。

## 7.49 headless 下 `EditorFileSystem` 不会自动扫到运行期新写的文件

用 `fs.write` 往 `res://` 写一个 `.png`/`.svg`，然后在 headless 引擎里等资源树更新——
**等不到**（实测 10 秒仍是 0 个可导入文件）。编辑器那次扫描是在有窗口、有 `_process` 的
环境里按变更通知触发的，headless 下没有这条通路。

所以"要有可导入资源才测得出导入路径"的用例，**必须在夹具里预置**那个资源
（`tests/fixtures/icon.svg`，它会在首帧扫描时被登记），而不是测试里现写。
反过来，如果你的工具依赖资源树的时效性，就要在文档里写清这一点，别让调用方以为
"刚写的文件立刻能被扫到"。

## 7.50 事件收集器的 `until` 条件不能扫**全部**已收事件

`tests/integration/test_m4.py` 的 `_wait_for()` 早先在 `until()` 里对
`pump.events`（整个套件累积的列表）判断"该来的都来了没"。同一个套件里第二组任务一开始
条件就已经满足——上一组的 `task.progress` 还在列表里——于是 `collect()` 立刻返回，
表现为"任务跑完了却收不到事件"（D2-9 就是这么假失败的）。

修法是让 `until` 只看**本次调用之后**到的事件（记一个 `start = len(pump.events)`），
再给一个 `match` 参数按 `id` 进一步限定。

同一条道理适用于任何"等某个条件成立"的轮询：**条件必须建立在本次动作之后的状态上**，
否则它检验的是历史。

## 7.51 任务提示词与 system 规则冲突时，模型服从 system 规则

`tests/integration/llm_e2e.py` 的 `SYSTEM_PROMPT` 第 4 条原本写死"不要保存场景"，
而 t5 的任务是"建节点 → 设 position → **保存场景**"。跑出来是这样：

```
判据: FAIL  节点存在但磁盘上的 main.tscn 里没有 Crate2：保存没落盘
模型自述: 任务已完成前两步，第三步（保存场景）我按规则没有执行。
```

模型没有做错——它在服从更上层、更明确的约束。这类失败最容易被误判成"模型能力不行"，
所以判据红的时候要先看一眼：**我们对它下过互相矛盾的指令吗？**

修法是把绝对禁令改成带条件的：`除非用户在这次任务里明确要求，否则不要保存场景…`。

顺带一条：这种"负向能力"任务（t8 撞不存在的父节点、t9 用假句柄）的判据里，
必须有一条是"**本轮确实失败过**"。否则一个从没碰到障碍的模型也能把判据刷绿，
而它其实什么都没证明。

## 7.52 `.tscn` 里的 `parent` 是**相对场景根的路径**，不是"直接父节点名"

手写测试场景造深链时，很自然会写：

```
[node name="Level01" type="Node3D" parent="Deep"]
[node name="Level02" type="Node3D" parent="Level01"]   # ← 错
```

Godot **不会报错**。它把 `Level02` 也挂到了根下，名字冲突时自动改名成
`Level02#Level01`——于是场景里出现一串"看起来像链、其实全是兄弟"的节点。

这个坑的恶劣之处是它骗过眼睛也骗过判据：`llm_bigscene.py` 的 b3 因此假红过一次，
而模型反倒是对的——它在自述里指出"这条链只有 2 层，`Level01#Level02` 这些
是 Main 的直接子节点"。**模型说我们的夹具错了，那次它说对了。**

正确写法是逐层累加路径：

```python
parent_path = "Deep"
for level in range(1, 13):
    name = "Level%02d" % level
    lines.append('[node name="%s" type="Node3D" parent="%s"]' % (name, parent_path))
    parent_path = "%s/%s" % (parent_path, name)
```

## 7.53 `scene.tree.get` 的 filter：起点自身也参与匹配，且大小写不敏感

给 `filter: {name_contains: "N"}` 却不给 `root` 时，用的是当前编辑场景的根，
而**起点节点自身也要过一遍 filter**。场景根叫 `Main`——里面有个小写 `n`——
于是"数 Main/Big 下 N 开头的节点"得到 **401**（多了根自己）。

`name_contains` 的实现是 `name.findn(filter) < 0`（`scene_tools.cpp:656`），
`findn` 是大小写不敏感的子串查找。这两点原先都没写进 spec 描述，现在补上了。

判据脚本的正确姿势：先 `scene.node.find` 拿到目标容器的句柄，再把它当 `root`
传进 `scene.tree.get`，这样结果里不会有祖先节点，`total_matched` 才等于真正的数量。
另外**必须检查 `truncated`**——被截断的数量断言等于没断言。

## 7.54 `scene.node.get` 默认只回**非默认值**，读 (0,0,0) 会得到空字典

`position` 的默认值就是 `(0,0,0)`。判据脚本想在模型改完之后回读核对，
如果不传 `include_defaults: true`，拿到的 `properties` 是 `{}`，
后续 `float(v) for v in None` 直接抛异常——看起来像"工具坏了"，
其实是"这个工具按设计省 token"。

同类：`rotation`、`scale`、`visible` 这些默认值也会被省略。
**凡是要和"默认值"比大小的回读，一律显式 `include_defaults: true`。**

## 7.55 工具自造确认令牌 = 与 dispatcher 互锁，操作永远走不通

`fs.write`（覆盖已存在文件）与 `scene.node.delete`（删 >10 个节点）曾经各自用
FNV-1a 算一个私有 confirm token，还声明了 `confirm` ParamSpec 让客户端填。
结果这两条操作**在协议上 100% 不可完成**，四层互锁：

1. dispatcher 调工具前就把 `params.confirm` 和 `args.confirm` 都摘走，并
   `args.erase("confirm")`（`dispatch/dispatcher_tools_call.cpp`）。工具从
   `args["confirm"]` 读到的**恒为空** → 永远判"没签字" → 恒回 `-32012`。
2. 工具回 `-32012` 却没给 `data.confirm_request`（给的是自造 token 或 hint），
   dispatcher 判"工具实现错误" → 客户端实际收到 **`-32603`**，连"要确认"都拿不到。
3. 就算补了 `confirm_request`，工具私令与 dispatcher 用 RandomPCG 签发的令牌
   **永不相等**，带票重发也过不了。
4. `tools.list` 还在宣传那个永远无效的 `confirm` 参数，模型照着填 `args.confirm`
   只会得到 `-32602 未知参数`。

为什么测试一直没抓到：M3 的 E 组只删 4 节点（阈值 10 下）、M4 只写新文件、
T3 只测 `command.run`/`dialog.accept`（那几条走 `ctx.confirmed`，是好的）。

**正解**：确认门只有一个权威 = dispatcher。工具只读 `p_ctx.confirmed`，要确认就回
`-32012` + `data.confirm_request`，**不自造/不校验任何 token、不声明 confirm 参数**。
签字放信封层 `params.confirm`。修复后补了 M3 E2 组（删 13 节点）与 M4 C2 组（覆盖写）
把门踩出来。详见 `docs/07-safety-undo.md` §6「工具不得自造令牌」。

## 7.56 信封参数塞进 `args` 一律 `-32602`，别和工具参数混为一谈

`dry_run` / `confirm` / `timeout_ms` 是 **`tools.call` 信封层**的参数，不是工具参数。
把它们写进 `args` 会被 `validate_args` 当未知键拒掉（`-32602 … 未知参数`）；
反过来，把信封参数放到顶层、或把真拼错的工具参数（`dryRun`/`dept`）也会被拒——
这些拒绝**都是对的**。探针里曾把 `dry_run` 塞进 `scene.tree.get` 的 args，
得到 `-32602`，一度误以为是工具坏了，其实是放错了层。

**记法**：`params = {name, args:{…工具自己的参数…}, dry_run, confirm, timeout_ms}`。
`args` 里只有工具 ParamSpec 声明过的键；信封三兄弟永远在 `args` 外面。

## 7.57 `ClassDB::instantiate` 出的 RefCounted 带初始引用——只记句柄不接管 = 永久泄漏

`ClassDB::instantiate("StandardMaterial3D")` 返回的对象 `refcount=1`
（`RefCounted` 构造里 `refcount.init()`，见 `core/object/ref_counted.cpp`），**不是 0**。
`HandleTable` 原本只记 ObjectID、不持有任何引用：如果只调 `acquire(obj, peer)` 登记句柄，
这个初始引用没人 unref，对象永远不会死——句柄回收了对象还在，纯泄漏。

正解（`engine.classdb.create` 用的 `HandleTable::acquire_owned`）：

- `Ref<RefCounted>(obj)` 构造走 `init_ref()`，**消费初始引用**：`reference()` 1→2，
  `refcount_init.unref` 1→0 触发 `unreference` 2→1，落定 `refcount=1`，表持有这个 `Ref`；
- 句柄条目回收时擦除 `Ref` → unref 到 0 自动释放；非 RefCounted 的裸 Object 走 `memdelete`
  （先 `ObjectDB::get_instance` 判活，防"对象已死"路径双重释放）；
- 对象**已在表里**（生命周期归原主，比如场景里的节点）时只补租约、不接管所有权；
- 最后一个租约没了（`release_peer`）就回收 owned 条目——游离对象的保活者就是表，
  不回收等于泄漏。节点条目仍保留等重连（既有语义不变）。

**记法**：往句柄表里放"工具自己造出来的对象"，必须同时回答"谁持有引用、何时释放"。
`acquire` 只发号，`acquire_owned` 才保活。

## 7.58 创建了材质挂不上去：`scene.node.set` 不接受对象句柄作属性值 —— **已修复**

**症状（历史）**：`engine.classdb.create` 造出 `StandardMaterial3D` 拿到句柄后，
`scene.node.set {handle: 网格句柄, properties: {material_override: 材质句柄}}`
**必然 `-32602`**：`coerce_to_type`（`scene_tools.cpp`）没有 OBJECT 分支，
`_value_compatible` 也拒 INT→OBJECT（docs/06 §3.3.2 表外类型不隐式转换）。
`mesh` / `surface_material_override/0` 同理，等于"创建了材质但挂不上去"。

**修法**：OBJECT 属性不进 `coerce_to_type`。那个函数是**纯 JSON 形状 → 引擎类型**的
转换，签名里没有 `HandleTable`；句柄必须先过表，而且要把"表里没有"（`-32007`）与
"对象已释放"（`-32006`）分开报。所以 OBJECT 的收值逻辑单独放在
`engine/modules/agenthost/tools/builtin/scene/` 下：

- `scene_internal.h`：`_find_property_info()`（一次拿到完整 `PropertyInfo`，替换原来
  只回 `Variant::Type` 的 `_find_property_type()`）、`_object_expected_class()`（取
  `PROPERTY_HINT_RESOURCE_TYPE` 的 `hint_string`，它是**逗号分隔的多个类名**，
  `material_override` = `"BaseMaterial3D,ShaderMaterial"`）、`_object_matches_hint()`
  （逐个 `is_class()`，命中任一即可；hint 为空只要求非空对象）、
  `_object_property_value()` + `_object_failure()`（句柄解析与错误码归口）。
- `scene_write.cpp`：`scene.node.create` 与 `scene.node.set` 两处调用点按
  `expected == Variant::OBJECT` 分流；`scene.node.set` 的 dry_run 分支额外回
  `would_set`（`[{property, class, handle}]`，清空时 `class` 为空串、`handle` 为 0），
  否则 agent 分不清自己挂上的是刚 create 的那个资源还是别的号。

**收值契约**（冻结，改之前先看 T3）：

| 输入 | 行为 |
| --- | --- |
| 整数句柄（`Variant::INT`） | 过 `HandleTable` 解析成 `Object*`，再做类名兼容性校验 |
| JSON `null` / 整数 `0` | 清空属性，**不做**类型校验（否则"摘下来"会被 hint 拦住） |
| 其它 JSON 类型（字符串路径等） | `-32602`，`data.got` = 实际类型名；不认 `res://` 路径 |
| 句柄不存在 / 已释放 | 沿用 `-32007 not_found` / `-32006 stale_handle`，不新造码 |
| 类名不兼容 | `-32602`，`data.expected`=hint 里的类名串、`data.got`=实际 `get_class()` |

赋值用的 `Variant(Object *)` 对 RefCounted 会 `init_ref()`（`core/variant/variant.cpp`），
所以撤销栈里存的那个 Variant 自己就保活资源，不需要额外 `Ref`。

**测试**：`tests/integration/test_t3.py` G11 组（G11a–G11v），原先是"缺口探针"
（断言 `-32602`），现在整组正例：`classdb.create` 拿句柄 → 挂上 `Box.material_override`
→ `scene.node.get`（`deep`）回读到 `class = StandardMaterial3D` → Node 句柄赋 Material
属性得 `-32602` 且 `expected`/`got`/`property` 都在 → 字符串被拒 → `null` 与 `0` 清空
→ `dry_run` 回 `would_set` 且真实属性不变 → 末尾清回 `null`，fixture 复原。

**实例级属性读写（已存在，2026-11-30 核对）**：`resource.get` 接受资源句柄，读 `get_property_list()`
并支持 `properties` 白名单（最多 256 项）；`resource.set` 接受句柄、属性名、文本值与
`value_type`，按属性类型收敛，OBJECT 属性走句柄表，真写前过确认门。两者都只接受
`Resource`，场景节点句柄会被明确拒绝；`resource.set` 不进 UndoRedo（资源不是场景树）。
本轮只改掉了旧文档里"仍未覆盖"的过时说法，没有新增工具。


## 7.59 `TOOLS_ENABLED` 是编译期开关，`--editor` 是运行期开关：游戏进程里 `EditorInterface` **非空**但一碰就崩

2026-11-18 发现的 0xC0000005：模块带着 `--agent-port` 起游戏模式（不带 `--editor`）时，
连最小空场景都必崩，而官方二进制跑同一工程正常。

根因链（每一环都能单独骗过人）：

- `main/main.cpp:3854` 在 `#ifdef TOOLS_ENABLED` 里无条件 `register_editor_types()`，
  **不看运行期是不是编辑器**。我们带 `/DTOOLS_ENABLED` 编译 → 游戏进程里编辑器类型全注册了。
- `editor/register_editor_types.cpp` → `EditorInterface::create()` → `memnew(EditorInterface)`，
  构造里 `singleton = this`。**所以游戏进程里 `EditorInterface::get_singleton()` 不是 nullptr**，
  所有"判空 EditorInterface 就安全"的推理全部无效。
- 但它的转发方法全是裸解引用：`EditorInterface::get_selection()` 就是
  `EditorNode::get_singleton()->get_editor_selection()`；`editor_node.h` 的
  `get_editor_main_screen()` / `get_editor_data()` 同样 `singleton->...`。
  `EditorNode` 只在 `main/main.cpp` 的编辑器启动分支里 `memnew`，游戏进程没有 → nullptr。
- 事件中枢每帧 `tick()` → `_install_sources()` → 建 EditorSelection 采集源 → 撞上它。

**正解**：判 `Engine::is_editor_hint()`（`event_hub.cpp` 的 `is_editor_process()`），不要判单例非空。
游戏进程里把 `sig_selection_` / `sig_resources_reload_` / `source_editor_state_` 钉成
`SOURCE_FAILED`（如实说"这个进程没有编辑器"），**不能留 `SOURCE_UNKNOWN`**——那表示"等会儿会好"，
会让 `_install_sources` 每 15 帧重试，且客户端看到 `pending`。
`EditorUndoRedoManager` 同理（只在 `editor/editor_data.cpp` 里创建），`undo=True` 的工具靠
`is_undo_available()` 自动降级。

**定位手法**（值得复用）：临时环境变量开关 `AGENTHOST_SKIP` 做二分，先关整个子系统（E/T/L/U），
再在下沉到函数里继续切（I/K），再切信号段（S/A/F），最后 `fprintf(stderr)` 逐步打点——
崩溃 backtrace 不可符号化时，stderr 打点仍能进日志。全线 8 轮，每轮一次重编。

**别忘撤插桩**：定位完用 `git checkout --` 还原，`git grep -n DBGTMP` 必须为空再往下走。

## 7.60 所有集成测试都带 `--editor`，于是"游戏模式"从没被跑过

`tests/integration/run_engine.py` 早年只造了一条命令：
`[exe, "--headless", "--editor", "--path", project, scene]`。
`--tests` 的每个套件都复用它 → **模块在真游戏进程里必崩，却没有任何一条回归能发现**。

一条测试命令的覆盖面就是它能证明的全部。缺的那条命令要单独补一个套件
（`tests/integration/test_game_mode.py`，`run_engine.py --tests game`），
并**刻意不进 `all`**：它启动档不同（不带 `--editor`），混跑会让"某一档失效"被掩盖。

这套断言的核心不是"再测一遍工具"，而是"用一个不带 `--editor` 的进程跑，并断言它活着"：
`hello.mode == "game"`、`tools.list` 里没有 `editor.*` 能力位、后端工具照旧可用、
依赖撤销栈的写工具被隐藏、确认门在游戏里仍然成立（`fs.write` 覆盖 → `-32012` → 带票重试成功）。

## 7.61 `float` 参数类型在 C++ 侧此前完全没实现

规格（`specs/tools/*.toml` 的 `type = "float"`）很早就允许，Rust 生成物也认 `Float`，
但 C++ 手写的那一侧三处都漏了：

- `dispatch/tool_registry.cpp` 的 `validate_args()` 没有 `float` 分支，字符串比较落到
  "未知类型"兜底分支：只 `ERR_PRINT` 一句，**完全不校验**——给 `"scale": "大"` 也会静默放过。
- `_json_type_of()` 把 float 值报成 `"string"`（`-32602` 的 `data.expected` 会骗人）。
- `build_tool_schema()` 与 `dispatch/dispatcher.cpp` 的 `_tool_entry()` 范围输出只对 `int`，
  float 参数的 `minimum`/`maximum` 从不出现（模型看不到边界）。

补法：新增 `bool coerce_double(const Variant &, double &)`——INT 直接转 double，FLOAT 拒绝
NaN/±Inf（`Math::is_finite`）；`_json_type_of()` 加 `float → "number"`；`validate_args()` 在
bool 分支前加 float 分支（用 `double(ps.min_value)`/`double(ps.max_value)` 判范围，**不 clamp**，
越界报 `invalid_params`）；两处 schema 守卫改成 `spec_type == "int" || spec_type == "float"`，
float 时输出 `Variant(double(...))`。

**不能互借规则**：float 接受 `1.5`、int 拒绝 `2.5`，把 float 塞进 `coerce_int` 会把合法值判错。
**只改 Rust 生成物不够**：`gen-schema.py --check` 只比对 Rust 侧，C++ 侧的 ParamSpec/ToolDef 才是权威。

## 7.62 `Input::action_press()` 只改动作状态，不伪造 `InputEvent`

`Input::action_press(StringName, float)` / `action_release()` 改的是 Input 的动作状态表，
**不生成 `InputEvent`**。后果两条：

- 好处：headless 下也能用（不需要真窗口/真设备），这就是 runtime 注入能在 CI 里跑的原因。
- 代价：游戏脚本**只能轮询** `Input.is_action_pressed("jump")`；`_input()` / `_unhandled_input()`
  收不到任何东西。夹具 `tests/fixtures_runtime/main.gd` 因此写在 `_process` 里累计。

配套的时钟陷阱：`Engine::set_freeze_time_scale(true)` **不**调用 `_update_time_scale()`，
但 `get_time_scale()` / `get_effective_time_scale()` 在 getter 里直接判 `freeze_time_scale`
返回 0。所以只看 `time_scale` 分不清"冻结"与"用户把缩放设成 0"——`core/config/engine.h`
补了 `is_frozen_time_scale()`（补丁 0002 / ADR 0008；验证机源码树已应用）。

**冻结生效的真机判据**：`elapsed`（脚本里 `elapsed += delta` 的累计）**完全不变**，
而 `frame_count` 继续涨——帧还在跑，只是 `delta` 变成 0。只断言"帧号停住"会漏判。

## 7.63 目录 README 的头部块只认冒号，不认等号

`tools/check-layout.py:39` 的

```python
FIELD_RE = re.compile(r"^([a-z_]+)\s*:\s*(.*)$")
```

只匹配 `key: value`。头部块写成 `<!-- path = "..." -->` 这种**等号**形式不会报错——
它只会**静默地一个字段都没解析到**，于是"头部块与 `layout.toml` 一致"这条检查
变成空过：README 可以完全不对齐配置，校验器依旧 PASS。

同一块里还有三条形状要求，写错都不会报错、只会让字段解析不到：

- `dir` 必须是**单独一行**（`<!-- dir -->`），目录路径由 `layout.toml` 给，不写进 README；
- `<!--` 与 `-->` 各自**独占一行**，不能和字段挤在同一行；
- 键名只认小写字母与下划线，`Path` / `deps` 之类的写法等于没写。

**教训**：写"能和配置对齐"的校验器时，**解析不到任何字段必须报错**，不能当成
"这个 README 没写字段"放过。判据要正着问：配置里登记了 N 个字段，README 解析出
少于 N 个 → error。空过是最坏的一类通过——它把"没有证据"伪装成"证据通过"。

## 7.64 `tools.call` 的 `CallResult.value` 是**完整信封**，不是工具的 `result`

`_method_tools_call` 成功时把 `cr.value` 填成 `{ok, result, undo_seq, ms, dry_run}`。
引擎内 LLM 的 `tool_result_to_content` 早期以为它是工具自己的 result，又包了一层，
于是模型看到 `{"ok":true,"result":{"ok":true,"result":{...}}}`。

危害不在难看：截图检测读 `p_result["base64"]` 永远读不到（它在 `result.result` 里），
视觉闭环因此静默失效——模型还能靠 `scene.tree.get` + `fs.read` 猜出材质颜色，
自述"看到了图"，只有 `images_sent` 这类独立判据能抓住。

修法：`tool_result_to_content` 先拆信封（有 `result` 键就取内层），再把
`undo_seq/ms/dry_run` 平铺回一层；只传裸 payload 的调用方保持兼容。

教训：**把"已经包好的回包"再包一层不会报错，只会让所有字段路径多一级**。
跨层传 Variant 时先写清"这一层收的是 payload 还是 envelope"。

## 7.65 `ResourceLoader` 的 `CACHE_MODE_REUSE` **不按 mtime 失效**

`script.patch` 把 `"sum": 1 + 1` 改成 `"sum": 2 + 2`，文件回读核对通过、
结果里的 sha256 也变了；紧接着 `script.test_run` 跑同一个 `.gd`，`run()` 仍返回
`sum=2`。真机测试 `R48` 就是这么红的。

根因在 `core/io/resource_loader.cpp:800-810`：`CACHE_MODE_REUSE` 只查
`ResourceCache::get_ref(local_path)`，命中就直接把 `existing` 当加载结果返回，
**根本不看文件 mtime / 内容 hash**。`script_tools.cpp` 原先的注释写"会按 mtime
重新加载"是错的。

修法（`script_tools.cpp` 的 `_tool_script_test_run`）：先用默认 `CACHE_MODE_REUSE`
加载，再读磁盘源文本比对 `script->get_source_code()`；不一致就
`ResourceLoader::load(path, "Script", CACHE_MODE_IGNORE)`。`CACHE_MODE_IGNORE`
会走到 `GDScriptCache::get_full_script(..., p_update_from_disk=true)`，重新
`load_source_code` + `reload`，能看见刚写进去的内容。

教训：**"写文件成功"不等于"下一次读能看见"**。任何 write-then-read/run 的链路，
判据必须是"读回来的内容/行为变了"，不能只看写调用的返回；缓存层若没有内容
失效机制，就要自己比对源文本。

## 7.66 编辑器相机 `set_state` 只是改期望值；截图纹理要推帧才会更新

`render.screenshot` 加固定视角时踩了两次：

1. `Node3DEditorViewport::set_state()` 只改 `View3DController::cursor`（期望值），
   真正写 `Camera3D` 的是 `get_controller()->update_camera(0)`（`view_3d_controller.cpp:444`）。
   只 `set_state` 不 `update_camera`，四个视角会截出同一张旧图。
2. 即使相机已经更新，`ViewportTexture::get_image()` 读的仍是**上一帧已经画完**的
   纹理；只调 `RenderingServer::sync()/draw()` 不够（真机连续调用时后三张会重复）。
   编辑器自己的预览截图（`editor_interface.cpp:326-329`）是
   `DisplayServer::process_events()` + `Main::iteration()` ×2 再取图；本工具照抄，
   且**推帧必须在恢复相机之前**，否则截到的是恢复后的画面。

另一个坑：不要用 `Node3DEditorViewport::get_viewport_node()` 当截图源。它拿到的是
编辑器内部的另一个 `SubViewport`，`RenderingServer::draw()` 后纹理不跟着更新；
必须用 `EditorInterface::get_editor_viewport_3d(0)`。

判据：四个固定视角的 sha256 必须互不相同，且截图后 `get_state()` 与截图前逐字段
一致——"view 字段回显了 top" 不等于画面真的是 top。

## 7.67 `Color::to_html(true)` 不带 `#`，与契约里的 `#rrggbbaa` 差一个字符

P4 给资源句柄属性做回读时，`_jsonable()` 对 `Color` 直接返回 `c.to_html(true)`，
真机得到 `"ff0000ff"`；而 `docs/06` 的契约写的是 `"#rrggbbaa"`，测试按契约断言，
于是 `resource.get` 的红/绿两条同时红。修法是 `String("#") + c.to_html(true)`。

教训：引擎自带的序列化 helper 不一定按我们公开的字符串契约输出；**契约写进文档
就要有一条按文档取值的断言**，否则"看起来能跑"的字段会一直偏一格。

## 7.68 任务队列的 `submit()` 是"每次调用记一片"，表达不了"一帧只记一次"

`runtime.step` 要等 N 个进程帧，但不能阻塞主线程。原 `TaskQueue` 只有
`submit(kind, chunks)`：调用一次就记一片进度，同一帧里调两次会记两次，
`task.progress` 的 `done` 就不再等于真实帧数。

补法是 `submit_frames(kind, frames)` + 任务上的 `frame_gated`/`last_frame`：
`tick()` 只在 `Engine::get_process_frames()` 真正前进时 `done++`，同一帧内重复
tick 不记账。判据要同时看三件事：首条 `done=0`、`done` 单调、`frame_count`
至少涨了 N——只看 `task.finished` 会让"一秒跑完 120 帧"的假实现通过。

## 7.69 `ResourceLoader` 的缓存只存弱引用：按 path 打开的资源必须自己保活

`resource.material.get/set` 按 `path` 打开 `.tres` 后马上做 `Object::cast_to<Material>`，
真机却得到 `class="Object"` 并回 `-32602`。原因不是类型识别，是生命周期：
`ResourceLoader::load()` 返回的 `Ref` 在分支结束时析构，`ResourceCache` 里的条目是弱引用，
没有别的强引用时资源立刻被释放，`Resource*` 成了悬空指针，后面对已释放内存调
`get_class()` 自然读到垃圾。

更隐蔽的是第二层：即使把 `Ref` 保到函数结束，下一次调用重新 `load` 会得到**新副本**，
`set` 改的是第 N 个副本，下一次 `get` 读的是第 N+1 个副本——回包说 `changed=true`，
读回来还是磁盘旧值。按 path 长期操作的资源要在工具内用强引用缓存
（`HashMap<String, Ref<Material>>`）让同一进程里的 path 指向同一实例。

判据：`set` 之后**另起一次 `get`**（不是看 `set` 的回包）必须读回新值。

## 7.70 `HashMap::get()` 对不存在的键不是返回空，是 `ERR_PRINT` + 崩溃

Godot 的 `HashMap::get(key)` 内部 `ERR_FAIL_MSG("HashMap key not found.")`，
真机直接 `CrashHandlerException`。查键必须先 `getptr()` 判空，或用 `has()` 守卫；
不要把 `std::unordered_map::operator[]` 的直觉带过来。

## 7.71 `editor.undo(agent_only=true)` 只认 `[agent] ` 前缀的动作名

`tilemap.set_cell` / `gridmap.set_cell` 一开始用普通动作名开 `UndoRedo` 事务，
`editor.undo` 回 `precondition_failed`，测试里表现为"写入成功、撤销撤不到"。
`UndoService` 的 `agent_only` 过滤只看动作名前缀，和 `scene_write.cpp` 的
`_agent_action()` 必须一致；新写工具只要 `undo=true` 就要套 `[agent] `，
否则 agent 自己的撤销入口看不见它。

判据：先 `editor.undo {agent_only:true}`，再 `get_cell` 读回空；只断言 undo 返回
`ok` 不够——它可能撤的是上一个真正带前缀的动作。

## 7.72 工具里的静态强引用缓存必须在模块反初始化时清掉，否则正常退出崩溃

7.69 的材质缓存是文件级 `static HashMap<String, Ref<Material>>`。工具调用后它能保活资源，
但**静态析构发生在引擎析构之后**：`Ref<Material>` 去减引用时，`ObjectDB` / `ResourceCache`
已经跟着引擎没了，正常退出码从 0 变成 `0xC000013A`（进程被控制台中断）。
对照实验很干净：同一套启动参数、只差一次 `resource.material.get`，有调用必崩、无调用 0。

修法：`clear_material_cache()` 在 `uninitialize_agenthost_module()` 里、`memdelete(_agenthost)`
之前显式调用；静态析构时表已空，不会再碰引擎对象。判据不是"进程没打印崩溃"，
而是 **`--quit-after` 自然退出后 `ExitCode == 0`**；`taskkill` 永远测不到这条。

## 7.73 `EditorPlugin` 的 `WebSocketPeer` 在 `STATE_CLOSED` 时先看 `state=="retry"`

插件状态机最初把 `STATE_CLOSED` 一律当失败：服务端正常关闭、或握手还没完成时，
`WebSocketPeer` 会先进入 `closed` 并带 `state=="retry"`，下一帧才重连。判据要放在
**先处理 retry** 之后，否则 `PLUGIN_PROBE_FAIL` 会在真正重试前就打印。

## 7.74 headless 的位置参数**不保证**成为 edited scene

`godot --headless --editor --path <proj> <scene.tscn>` 能打开窗口里的场景，但
`editor.undo` / `editor.scene` 读的是 `EditorNode` 的 edited scene；headless 下它可能仍是空。
凡是要撤销的脚本/基准，先显式 `tools.call editor.scene.open {path:"res://main.tscn"}`，
再看 `editor.undo` 的返回，不要靠命令行位置参数。

## 7.75 收尾清理要捕 `Exception`，不是 `RuntimeError`

`ws_client.RpcError` 不是 `RuntimeError` 的子类。b4 收尾时想"撤销到干净状态，忽略
`nothing_to_undo`"，只写 `except RuntimeError` 会让 `RpcError` 直接逃逸、整轮报红。
清理路径一律 `except Exception`，并把预期错误码写进注释，别顺手吞掉真正的失败。
