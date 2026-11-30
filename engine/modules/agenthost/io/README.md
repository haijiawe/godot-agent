<!-- dir
purpose: TCP 监听、WebSocket 握手、帧泵、连接生命周期（M1 主线程，M4 独立线程）
owner: engine
layer: 2
depends: [protocol, metrics]
forbidden: [tools, editor, undo]
file_types: [.cpp, .h, .md]
max_files: 20
-->
# io/ — 传输层

一句话：**把 socket 里的字节变成 `RpcHandler::on_message()` 的一次调用，再把返回的 Dictionary 变回字节。**

这一层只知道"连接"和"帧"，不知道工具是什么、不知道场景树、不知道编辑器的存在。
它上面是 `dispatch/`（谁处理请求），下面只有 `protocol/`（怎么编解码）和 `metrics/`（计数）。

```
socket ──► WSServer::poll() ──► io::decode_frame() ──► RpcHandler::on_message()
                                                              │
socket ◄── WebSocketPeer ◄── JSON::stringify() ◄──────────────┘
```

## 这里有什么

| 文件 | 行数 | 干什么 |
|---|---|---|
| `ws_server.h` | 301 | `WSServer` 的接口。PIMPL 到 `Peer`，**头文件不依赖 websocket 模块** |
| `ws_server.cpp` | 1414 | 监听、收连接、泵连接、握手门禁、发帧、关闭与回收、统计；两种线程模式共用同一份代码 |
| `rpc_codec.h` | 124 | JSON-RPC 2.0 的纯逻辑：帧/消息解析、响应编码。**零 socket 依赖** |
| `rpc_codec.cpp` | 300 | 上面那些函数的实现（含 JSON 数字归一化，见下） |

拆成两个编译单元是有意的：`rpc_codec` 不碰 socket、不起任何引擎子系统，
将来做单元测试可以只链它；`ws_server` 才是那个"必须有 TCPServer 和 WebSocketPeer"的部分。
`rpc_codec` 全程单线程、无共享状态；`ws_server` 的状态按"谁能碰"分成三块，见下面的线程模型一节。

### 一个必须知道的坑：JSON 里没有"整数"

Godot 的 JSON 解析器把**所有**数字都变成 `double`
（`core/io/json.cpp:393` `double number = String::to_float(...)`）。于是客户端发的
`"id": 1`、`"depth": 2` 到我们手里是 float 1.0 / 2.0，`id` 类型校验和工具参数类型
校验会一起失败。所以 `decode_frame()` 在分类之前先跑一次
`_normalize_json_numbers()`（`rpc_codec.cpp:130`），把**值恰好是整数**的浮点还原成
`INT`：`position.x = 1.5` 仍是 float，语义不变；超过 2^53 的整数在 double 里本就不
精确，转换没有额外损失。修在入口一次，而不是让每个校验点都去理解"float 也可能是整数"
——那样每加一个校验点就会漏一次。

## 两种线程模式（同一份二进制）

M4 的第一刀是把 socket 轮询搬出主线程，但**默认关**、由 `--agent-io-thread` 打开。
一个二进制两种行为，是为了能做 A/B 基准：同一台机器、同一个产物，
只差一个命令行开关，`bench_rtt.py` 跑两遍就能把"线程带来的收益"和"编译差异"分开。

| | 默认（主线程） | `--agent-io-thread`（IO 线程） |
|---|---|---|
| 谁调 `WebSocketPeer::poll()` | 主线程，每帧一次 `poll(budget)` | IO 线程，自己的循环 |
| 谁调 `io::decode_frame()` | 主线程 | IO 线程 |
| 谁调 `RpcHandler::on_message()` | 主线程 | **仍然是主线程**（经 `MessageQueue` 投递） |
| 谁写响应 | 主线程直接 `send_text` | 主线程入 outbox，IO 线程写出 |
| `get_stats()` 的 `io_thread` | `false` | `true`（线程创建失败时也是 `false`） |

**关掉开关时行为与 M1–M3 逐字节等价**：`io_thread == nullptr` 就是唯一判据，
所有分支都写成 `if (io_thread != nullptr) { 新路 } else { 老路 }`，老路一行没改。
这不是"重构顺手统一了代码"，因为 A/B 基准要求两边只差一个变量。

### 独占所有权（这条是安全性的全部依据）

`WebSocketPeer` **不是线程安全的**：上游 `modules/websocket/` 整个目录 grep
`Thread|Mutex` 零命中，它从来没被设计成跨线程使用。所以这里不靠锁，
靠一条约定：**一个 peer 对象从 accept 到 delete 只被一个线程碰**。

- 创建者（`accept_one`）就是 owner，`Peer::owner_thread` 记下 `Thread::get_caller_id()`。
- 所有 peer 级方法入口都有 `DEV_ASSERT(Thread::get_caller_id() == p_peer->owner_thread)`
  （`dev_build` 才编进去，正式构建零开销）。
- 需要跨线程的信息一律走两条队列，不共享对象：**inbox**（IO→主）是
  `MessageQueue::push_callablep` + 自定义 `CallableCustom`，**outbox**（主→IO）是
  `Mutex` 保护的 `Vector<OutMsg>`。

主线程永远不调用 `ws->poll()`、`accept_stream()`、`send_text()`、`close()`
——它只会 `_enqueue_out()`。IO 线程永远不碰 `Object`/`Node`/`ClassDB`、
也永远不调 `handler->on_message()`。这条线一旦破了，症状是"偶发崩在
`ClassDB` 或 refcount 上"，且只在真机高负载时出现。

### 关闭顺序（写错就在退出时崩）

```
主线程: request_stop()        // 置 io_stop_requested，IO 循环自己看到
主线程: wait_for_stop()      // Thread::wait_to_finish()，必须等它真的退出
主线程: _drain_side_queues() // 补做 on_peer_gone / 释放 retired
主线程: 逐个 close + memdelete(Peer)  // WebSocketPeer 的 Ref 在这里才放
主线程: memdelete(io_thread)
```

为什么不能反过来：`WebSocketPeer` 是 `RefCounted`，它的析构会碰引擎单例与
内存分配器；让 IO 线程去 free 它，等于在退出路径上制造一次跨线程析构。
为什么 IO 循环里不 free：同上，IO 线程只把 `Peer*` 推进 `retired_peers`，
真正的 `memdelete` 由主线程在下一次 `poll()` / `stop()` 里做。

### 新增的统计字段

`get_stats()` 在原 17 个键之外新增：`io_thread`、`inbox_depth`（已投递未处理）、
`inbox_dropped`、`outbox_depth`、`frames_decoded`、`io_loops`、
`decode_us_p50` / `decode_us_p99`（`metrics/histogram.h` 的 64 桶直方图，
IO 线程写、主线程读，内部是 `std::atomic`，所以不需要额外加锁）。

`inbox_depth` 长期不归零就是"主线程饿死"的直接证据；`decode_us` 是给
"搬走解帧到底省了多少"用的——它现在不在主线程的预算里了。

> 关于提速幅度的实话：搬走 IO 线程能让**写响应不再多等一个帧边界**
> （默认模式下 `send_text()` 只是把帧放进 wslay 的出站队列，真正写出要等
> 下一次 `poll()`），并让主线程不再做 socket syscall 与 JSON 解析。
> 但工具执行仍然必须回到主线程，而 headless 编辑器每帧被
> `platform/windows/os_windows.cpp:2647` 的 `add_frame_delay()` 睡掉
> `low_processor_mode_sleep_usec`（默认 6900 µs）——所以 p50 仍有半帧量级的下限。
> 想再往下压，得让 `thread=any` 的方法（`agent.stats`、`tools.list`）直接在
> IO 线程执行，而不是继续优化 C++ 热路径。

## 每帧预算怎么花

`poll(uint64_t p_budget_us)` 的行为：

1. **收连接**：最多 8 个/帧（`kMaxAcceptsPerPoll`）。每个新连接要做一次 HTTP
   握手解析，不是零成本，一次 poll 不能把预算全吃掉。
2. **泵连接**：从 `cursor` 开始轮转，每个连接 `poll()` 一次、读完可用包，
   每次循环检查已用时间（`OS::get_singleton()->get_ticks_usec()`）。
   预算用完立即停，`cursor` 留在停下的位置——**这样饥饿是轮转的，不是按数组顺序的**：
   一个总有大包要读的连接不会把后面的连接饿死。
3. **回收**：先标 `retired`，本轮末尾统一 `memdelete`。遍历中删元素会让索引错位，
   这类 bug 在"能跑"的时候完全看不出来，只在第 N 个连接断开时炸。
4. **给 dispatch 留预算**：把剩余预算传给 `RpcHandler::on_frame()`，
   让分片任务（长工具调用）在同一次 poll 里有机会继续推进。

预算是**软**的：一个 `JSON::parse` 不能被打断，所以单次 poll 可能超预算。
预算控制的是"还继续不继续"，不是"单步的上限"。`get_stats()` 里的
`last_poll_us` 就是这个软预算实际花掉的量，超过 4000 µs
（`specs/capabilities.toml` 的 `main_thread_budget_us_per_frame`）就是回归。

## 连接生命周期

```
accept ──► STATE_CONNECTING ──(WS 握手)──► STATE_OPEN ──► 握手门禁 ──► 正常收发
             │                                │                        │
             │ 5 s 未完成                     │ 5 s 没 agent.hello      │ close()
             ▼                                ▼                        ▼
          close(1008)                     close(1008)             STATE_CLOSING
                                                                            │
                                                                      STATE_CLOSED
                                                                            │
                                                                    回收 + on_peer_gone
```

状态转换只有两个驱动源：`WebSocketPeer::get_ready_state()` 的变化，
和三个超时（`kHandshakeTimeoutMs` / `kIdleTimeoutMs` / 出站缓冲上限）。

几个刻意的取舍：

- **超配额时不拒绝 TCP，而是收下再 `close(1008)`**（`kMaxPeers = 4`）。
  直接不 accept 的话，客户端看到的是"TCP 连上了但什么都没发生"，
  比一个明确的 1008 更难查。
- **`CLOSING` 态不删 Peer**。`close()` 在 OPEN 态只是把关闭帧排进队列，
  真正的关闭要靠后续 `poll()` 推。这时候删对象，关闭帧就永远发不出去。
- **`stop()` 用 `close(-1, ...)`**：`p_code < 0` 在 `wsl_peer.cpp:837` 里
  意思是"立刻 `STATE_CLOSED` + 断 TCP"，不排关闭帧——退出时不能让用户等握手告别。
- **`on_peer_gone` 只对 `requests > 0` 的连接回调**。没跑过任何 dispatch 的连接，
  `dispatch/` 那边没有它的状态，回调只会让那边白做一次清理。

## 心跳与死连接检测

三个计时器，管三件不同的事，别合并：

| 计时器 | 值 | 判什么 | 由谁实现 |
|---|---|---|---|
| WS Ping/Pong | `kHeartbeatMs` = 15 s | **对面还活着吗** | `WebSocketPeer::set_heartbeat_interval()` |
| 握手超时 | `kHandshakeTimeoutMs` = 5 s | 连上了但一直不 `agent.hello` | 本层 `pump_peer()` |
| 空闲超时 | `kIdleTimeoutMs` = 120 s | 活着的客户端还要不要用 | 本层 `pump_peer()` |

WS 层心跳不能省：TCP 半开连接是**静默**的——客户端进程被杀、网线拔掉，
我们这边的 socket 收不到任何事件，只能靠"多久没数据"这种慢检测。
`wsl_peer.cpp:709` 的语义是：每个间隔发一次 Ping，如果上一个 Ping 还没收到 Pong
就 `close(-1)` 硬关。所以死连接大约 **2×15 s** 内被发现，而不是等 120 s 的空闲超时。

它和空闲超时不冲突，因为判的是两件事：Ping/Pong 是协议层，任何合规客户端
（浏览器、`websockets`、`tokio-tungstenite`）都会**自动**回 Pong；
而"15 s 心跳、120 s 不发请求"是完全正常的——agent 在想事情的时候不该被踢掉。

> **已知误判窗口（必须知道）**：`wsl_peer.cpp:709` 的心跳判定在
> `wslay_event_recv()`（同文件 :732）**之前**执行。也就是说，如果主线程停了
> 超过 2×interval（约 30 s），一个已经躺在内核缓冲里的 Pong 还没被读，下一帧
> `poll()` 会先看到 `heartbeat_waiting == true` 就直接 `close(-1)`——
> 一条完全健康的连接被误杀。
>
> 什么时候主线程会停 30 s：大场景导入、资源重导入、脚本热重载、断点。这些都是
> 编辑器日常。代价是 agent 侧一次重连（可恢复，客户端应按"断开即重连 + 重新握手"写），
> 而不是数据损坏。M4 搬上 IO 线程后这个窗口会消失（IO 线程不受主线程停顿影响），
> 在那之前如果误杀变成实际问题，就把间隔调到 60 s（死连接检测变成 ~2 分钟，
> 和 `kIdleTimeoutMs` 同量级）。

> 另一个副作用：`close(-1)` 是我们不控制的硬关，所以这类断开在统计里表现为
> `last_close_reason` 不变、`peers` 减少。要查"为什么掉了"就看服务端日志里
> 有没有 `dropping closed peer`，不要指望 close code——对端已经死了，没人收得到。

## 握手门禁

`specs/protocol.toml [connection]` 定死：

```toml
unauthenticated_methods = ["agent.hello"]
pre_handshake_error     = -32003          # capability_denied
pre_handshake_policy    = "reply_then_close"
```

所以未握手的连接调 `tools.list` —— 先回一条 `-32003`（带 `data.need = "handshake"`
和 `data.method`），**然后** `close(1008)`。

代码里必须分成两步（`close_after_reply` 标记 + `flush_pending_close()`）：
`close()` 会把 `ready_state` 变成 `CLOSING`，而 `send_json()` 只往
`STATE_OPEN` 的连接写——先关就回不了包。这是这一层唯一一个"顺序错了就静默丢包"的地方。

批量帧里遇到违规，**后面的消息一律不执行**：已经判定这条连接违规，
继续跑剩余部分等于给了它额外能力。

> 规范变更记录：早期 `docs/05-protocol.md:12-14` 写的是"未握手用
> `-32011 precondition_failed`"，理由是"前置条件不满足不是能力不足"。
> 后来 `specs/protocol.toml` 改成了 `-32003`（`tests/integration/test_m1.py`
> 按 -32003 断言），实现以 `specs/` 为准。文档侧应由 docs 的负责人同步。

## 批量的处理

`[frames] batch.max = 64`。一批**顺序执行**，因为写操作之间可能有依赖
（先建节点再给它设属性）。响应收集成一个数组回；整批都是通知就不回包。

超过 64 条**整帧拒绝**（`-32013 quota_exceeded`，`data.limit`/`data.count`），
不是"执行前 64 条再报错"——`docs/05-protocol.md:217` 规定一条 batch 对应一次 Ctrl+Z，
执行一半再拒会让撤销栈里留下一个"用户没批准过"的事务。

## 背压与慢客户端

`socket → WebSocketPeer` 之间有一个出站缓冲。对面不读、我们又一直发，
这个缓冲会一直涨——一条 2 MB 的截图加上不断重试就能把引擎的内存吃满。
所以 `get_current_outbound_buffered_amount() > 16 MiB`（`kMaxOutboundBufferedBytes`）
就直接 `close(1008, "client too slow")`，而不是继续排队。

发送失败（`send_text` 返回非 OK）时**不重试**：那基本等价于连接已经坏了，
重试只会变成无限循环。直接 `close(1011)`。

## 未实现，以及为什么

- **二进制上行帧**：M1 客户端只发文本。收到二进制帧计数（`dropped_binary`）后丢弃，
  但**不断开**——断开会让一个"方向写反了"的客户端无限重连，比丢一帧更难查。
  下行二进制（`__bin__` 引用）在 `specs/protocol.toml [binary]` 里有定义，M2 才做。
- **多客户端公平调度**：现在是轮转 + 软预算，没有按请求优先级调度。
  4 个客户端的场景用不上，M4 上线程时一起做。
- **`close_only` 策略**：`pre_handshake_policy` 的另一个取值没有实现。
  规范里它是备选，不是配置项——真要支持就得先生成配置读取代码，
  而那属于 `runtime/` 的事。
- **TLS**：`TCPServer` 不带 TLS。M1 假设监听口只在 localhost 或可信网络。
  对外暴露必须先有认证，见 `docs/07-safety-undo.md`。

## 怎么验证

独立编译（不需要跑 scons，也不碰构建目录）：

```
cl /c /std:c++17 /Zc:__cplusplus /EHsc /utf-8 /bigobj /W4 /MD /O2 ^
   /DWINDOWS_ENABLED /DWASAPI_ENABLED /DWINMIDI_ENABLED /DTYPED_METHOD_BIND ^
   /DWIN32 /DWINVER=0x0A00 /D_WIN32_WINNT=0x0A00 /DNOMINMAX /D_WIN64 ^
   /ID:\Godot /ID:\Godot\modules /ID:\Godot\modules\agenthost ^
   /ID:\Godot\modules\websocket /ID:\Godot\platform\windows ^
   ws_server.cpp rpc_codec.cpp
```

两个容易踩的坑：`/utf-8` 不能省（本机代码页 936，缺了中文字面量报
`error C2001`）；`/ID:\Godot\platform\windows` 不能省（`core/typedefs.h:46`
include 了 `platform_config.h`）。

第三个坑是**线程模式**：`SConstruct:1227-1229` 在 `env["threads"]`（默认 True）时
`env.Append(CPPDEFINES=["THREADS_ENABLED"])`。少了这个宏，`core/os/thread.h:47`
走 `#else // No threads.` 分支——`Thread::start()` 变成 `void start() {}`、
`Mutex`/`MutexLock` 全变成空操作（`core/os/mutex.h:44`）。
也就是说：**不带 `THREADS_ENABLED` 的独立编译会"通过"，但它验证的是一个
没有线程的引擎**，这种通过没有任何意义（会报 `Thread::start` 返回 void 之类的假错，
或者更糟——静默通过但锁全是空操作）。本仓库的 `%TEMP%\tu-threads.ps1` 就是
多带这个宏的那一版脚本。

调试输出是编译期开关，默认**完全不存在**（零开销、不打日志）：

```
/DAGENTHOST_DEBUG_IO
```

打开后 `ws_server.cpp` 的 `AGENTHOST_DBG(...)` 会打 ACCEPT / peer 状态 /
PACKET / 帧处理入口 / hello 结果。做成开关而不是常开 `print_line`，是因为
每连接每帧都写 stdout 会拖慢 `--headless` 主循环，还会把真正的 `WARN_PRINT`
淹掉。

还有第三种构建形态要能过：`scons module_websocket_enabled=no`（websocket 模块缺席）。
那时走的是 `ws_server.cpp` 末尾 `#else` 的降级实现——接口全在、`listen()` 返回
`ERR_UNAVAILABLE` 并 `WARN_PRINT`，不假装成功。验证方式是在 `-I` 最前面放一个
遮蔽用的 `modules/modules_enabled.gen.h`（只 define `MODULE_AGENTHOST_ENABLED`），
三个变体都应该是 EXIT=0 且零告警。降级分支里的桩函数**故意不写参数名**，
就是为了不在那儿刷 C4100。

端到端的行为验证在 `tests/integration/test_m1.py`：起一个 headless 引擎，
连上 4141，走 `agent.hello` → `tools.list` → `scene.tree.get`，
再校验未握手发 `tools.list` 会收到 `-32003`。