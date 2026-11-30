# 04 · 架构

## 1. 分层

```
┌────────────────────────────────────────────────────────────────────┐
│  agent / LLM / 人的脚本                                             │
└───────────────┬────────────────────────────────────────────────────┘
                │ MCP (stdio) 或 直连 JSON-RPC (WS)
┌───────────────▼────────────────────────────────────────────────────┐
│  control-plane/  (Rust, 独立进程, 可无)                             │
│   mcp/  llm/  policy/  schema/  record/                             │
└───────────────┬────────────────────────────────────────────────────┘
                │ JSON-RPC 2.0 over WebSocket  (docs/05)
┌───────────────▼────────────────────────────────────────────────────┐
│  engine/modules/agenthost/  (C++17, 编译进引擎)                     │
│  ┌──────────┐ ┌──────────┐ ┌──────────┐ ┌────────┐ ┌────────────┐  │
│  │transport │→│ session  │→│dispatch  │→│ tools  │→│ 引擎 API    │  │
│  │ TCP+WS   │ │ caps     │ │marshal   │ │registry│ │ ClassDB…   │  │
│  └──────────┘ └──────────┘ └──────────┘ └────────┘ └────────────┘  │
│        ↑                                     ↓                      │
│        │                              ┌──────────────┐              │
│        └──────────────────────────────│ undo/ events │              │
│                                       └──────────────┘              │
└───────────────┬────────────────────────────────────────────────────┘
                │ 进程内直接调用，零编组
┌───────────────▼────────────────────────────────────────────────────┐
│  engine/godot/  (上游, 只读 + patch)                                │
│  core/  scene/  servers/  editor/  modules/  platform/  drivers/    │
└────────────────────────────────────────────────────────────────────┘
```

**依赖方向单向**：`control-plane → 线协议 → agenthost → engine`。
`agenthost` 不知道 MCP。联网只有两处，而且都写死：监听自己的端口，以及引擎内 LLM 循环
出站的那一条 HTTPS（`dispatch/llm_stream.cpp`，见 docs/05 §6.1）。外部编排（MCP、多模型、
策略）不在这一侧。

### 模块内的真实依赖（M3 落地后的样子）

上面那张图是**分层意图**；写到 M3（撤销接进来）之后，`agenthost` 内部的依赖
长这样——注意 `runtime` 是唯一同时认识两侧的地方，这是刻意的：

```
                runtime/  (AgentHost 单例：生命周期、命令行开关、每帧泵)
                 │  │
        ┌────────┘  └────────────┐
        ▼                        ▼
   dispatch/                 undo/
   （路由、能力位、           （UndoService 接口 +
     工具可见性、配额）          EditorUndoService /
        │                    NullUndoService）
        │ 只认识 forward-declared UndoService*
        ▼                        ▲
   tools/builtin/ ───────────────┘
   （scene_tools / engine_tools / 将来的 editor_tools）
     ↑ 通过 ToolContext::undo 拿到指针，不 include undo/ 的实现头
```

四条纪律：

1. **`runtime → undo`**：撤销服务是进程级单例（一个编辑器只有一个撤销栈），
   由 `AgentHost` 持有并注入。放别处就会出现"agent 建的节点在一个栈上、
   它撤的动作在另一个栈上"，用户按 Ctrl+Z 撤不动。
2. **`dispatch` 不认识 `undo/`**：dispatch 只存一个前向声明的 `UndoService*`，
   以及一个**由 runtime 注入的问询函数**（`UndoAvailabilityFn` + `void*` 上下文），
   可见性判据（`_is_visible()`）每次现问这个函数。**不能存一个算好的布尔**：
   撤销栈是编辑器起来之后才存在的，模块在 SCENE 级初始化时就构造，那一刻
   `EditorUndoRedoManager::get_singleton()` 还是 `nullptr`，缓存下来就是永久
   false（实测后果：`--agent-write` 下所有写工具从 `tools.list` 消失）。
   注入函数指针也保住了分层：dispatch 连 `undo/undo_seam.h` 都不用 include。
3. **`tools/` 只经 `ToolContext` 摸撤销**：工具不自己 `create_undo_service()`，
   也不 include `undo/undo_service.h`（需要 `undo/undo_seam.h` 的类型定义，
   但拿到的实例始终是 runtime 注入的那一个）。
4. **`undo/` 必须显式钉历史，不许隐式推断**：`EditorUndoRedoManager::create_action`
   的 `p_custom_context` 必须传 `get_edited_scene_root()`。传 `nullptr` 时代码不报错，
   历史由第一条 `add_do_*` 的操作数反推；而新建节点的第一条登记是游离节点的
   `keep_alive`，反推失败 → 整条 action 落 `GLOBAL_HISTORY` → 用户切到别的场景按
   Ctrl+Z，撤掉的是原来那个场景里的 agent 操作。同一个"显式优于推断"原则下还有
   两条：撤销动作名必须带 `"[agent] "` 前缀（`editor.undo(agent_only=true)` 靠它认），
   句柄失败必须区分 `not_found` / `stale_handle`。细节与源码行号见 `07-safety-undo.md`
   的「撤销历史必须钉在当前编辑场景」。

一句话概括：**runtime 是接线工，dispatch 与 undo 互不相识，tools 通过接缝摸两端。**

## 2. 模块内部结构

**这是磁盘上真实的树**（P5 补工具后：规格 78 个工具全部实现；写档可见 60 个，
危险档 72 个——编辑器进程里比写档多 12 个；runtime 的 4 个控制/注入/步进在编辑器里都隐藏；
`engine.classdb.call` / `set` 只在 full 档）：

```
engine/modules/agenthost/
├── README.md                     这一层干什么、不干什么
├── config.py                     can_build / configure
├── SCsub                          源码收集（9 行 glob + CPPPATH 修复）
├── register_types.h/.cpp          模块生命周期（MODULE_INITIALIZATION_LEVEL_SCENE）
│
├── protocol/                      线协议镜像：生成物 + 接缝，不含业务
│   ├── errors.gen.h               ← tools/gen-protocol.py 生成，别手改
│   ├── errors.h                   错误码 → Error 的薄封装
│   ├── rpc_seam.h                 RpcSink / RpcHandler：io ↔ dispatch 的唯一接缝
│   └── README.md
│
├── io/                            只碰 socket，不碰引擎状态
│   ├── ws_server.h/.cpp           TCPServer + WebSocketPeer + 每 peer 状态机
│   ├── rpc_codec.h/.cpp           帧编解码 + JSON 数字归一化
│   └── README.md
│
├── dispatch/                      调度与会话
│   ├── dispatcher.h/.cpp          路由、能力位、可见性双门槛、配额、每帧泵
│   ├── dispatcher_tools_call.cpp  单条调用：信封参数、确认门、撤销登记
│   ├── dispatcher_batch.cpp       tools.batch：串行复跑 tools.call，失败即停 + 回滚
│   ├── tool_registry.h/.cpp       ToolDef 注册表、JSON Schema 导出
│   └── README.md
│
├── handle/                        ObjectID 句柄 + 每会话租约
│   ├── handle_table.h/.cpp
│   └── README.md
│
├── runtime/                       AgentHost 单例：生命周期、命令行、接线
│   └── agent_runtime.h/.cpp
│
├── metrics/                       固定桶直方图（零引擎依赖，可单独测）
│   └── histogram.h/.cpp
│
├── event/                         事件采集与出站
│   ├── event_hub.h/.cpp           信号源接线、每帧合并、限流与丢弃
│   ├── engine_logger.h/.cpp       Logger 子类，把引擎日志变成 log 事件
│   ├── task_queue.h/.cpp          帧切片任务队列（task.progress / task.finished）
│   └── README.md
│
├── tools/
│   └── builtin/                   手写工具（直接子项 16 个，到 layout 宽度上限）
│       ├── scene/                 scene.* + animation.* + tilemap/gridmap.*
│       │   ├── scene_tools.cpp / scene_write.cpp / scene_internal.h
│       │   ├── animation_tools.cpp
│       │   ├── tilemap_tools.cpp
│       │   └── README.md
│       ├── resource/              resource.* / fs.* / engine.info|stats / render.screenshot / material.*
│       │   ├── resource_tools.cpp / resource_fs_tools.cpp / resource_import_tools.cpp
│       │   ├── engine_render_tools.cpp
│       │   ├── material_tools.cpp
│       │   ├── resource_internal.h
│       │   └── README.md
│       ├── runtime/               runtime.* + audio.bus.*（见该目录 README）
│       │   ├── runtime_tools.cpp / audio_tools.cpp
│       │   └── README.md
│       ├── editor_tools.cpp       editor.undo / selection.get / scene.open
│       ├── engine_tools.cpp       engine.classdb.describe
│       ├── editor_ui_tools.cpp    editor_ui 的注册表与 ParamSpec
│       ├── editor_ui_read_tools.cpp   query / hold / observe / command.list / viewport.get
│       ├── editor_ui_view_tools.cpp   camera / focus / command.run
│       ├── editor_ui_write_tools.cpp  input.* / dialog.cancel|accept
│       ├── editor_ui_internal.h   editor_ui 共用 helper
│       ├── editor_ui_risk_internal.h  风险分级表 + 快捷键派发（T3 用）
│       ├── input/                 T3 视口输入注入（见该目录 README）
│       │   ├── input_internal.h          事件计划与坐标换算 helper
│       │   ├── viewport_pointer_tools.cpp  click_at / drag
│       │   ├── viewport_gizmo_tools.cpp    gizmo_drag / box_select
│       │   └── README.md
│       ├── logs/                  logs.list / logs.read（见该目录 README）
│       ├── script/                script.create / patch / test_run（见该目录 README）
│       ├── register_builtin_tools.h/.cpp
│       └── README.md
│
├── ui/                            编辑器内面板（只渲染快照，不碰后端）
│   ├── agent_dock.h/.cpp          EditorDock 子类：端点、最近调用、事件流
│   └── README.md
│
└── undo/                          撤销接缝（dispatch 只认前向声明）
    ├── undo_seam.h                UndoService 抽象 + UndoOutcome + 工厂
    ├── undo_transaction.h/.cpp    真事务（整体 TOOLS_ENABLED 守卫）
    ├── undo_service.h/.cpp        EditorUndoService / NullUndoService
    ├── dry_run.h/.cpp             计划收集（两种构建都编）
    └── README.md
```

有几处与早期设计**不一样**，是为了不制造第二份真相：

- 没有 `agenthost.h/.cpp`（单例就是 `runtime/agent_runtime.*` 的 `AgentHost`），
  也没有 `transport/` 与 `core/`——它们合并成了 `io/` 与 `dispatch/`。
- 没有 `editor/` 子目录：编辑器专属工具在 `tools/builtin/editor_tools.cpp`，
  用 `#ifdef TOOLS_ENABLED` 守卫，而不是靠目录名隔离。
- 工具**不是**一个工具一个文件：`scene_tools.cpp` 存只读、`scene_write.cpp` 存写，
  按"有没有撤销"拆而不是按对象类型拆（写工具都要摸 `ToolContext::undo`，
  放一起才看得出三处登记的对称性）。

**这份树由 `tools/check-layout.py` 的目录登记保证不漂移，`specs/layout.toml` 是唯一真相。**
想改结构：先改 `specs/layout.toml`，再改目录与 README 头部块，最后跑检查器。

## 3. 线程模型（这是最容易做错的地方）

引擎里有三类线程，必须分清：

| 线程 | 谁创建 | 能做什么 | 绝对不能做什么 |
|---|---|---|---|
| **主线程** | 引擎 | 一切引擎状态操作 | 阻塞等待网络（会掉帧/卡编辑器） |
| **IO 线程**（我们，1 个） | `Thread` | socket 读写、JSON 解析、纯数据判定 | 碰场景树、碰 `Object` 属性、创建 `Node` |
| **worker 池** | `WorkerThreadPool` | 只读查询、文件 IO、编码 | 同上 |

### 关键 API（已核实）

```cpp
// 判断自己在哪个线程 —— core/os/thread.h:130
Thread::is_main_thread();   // 只有主线程 caller_id == MAIN_ID，零校验开销

// 跨线程投递到主线程 —— core/object/message_queue.h:118
MessageQueue::push_callablep(Object*, const StringName&, const Variant**, int);

// flush 点（自动，无需我们驱动）：
//   main/main.cpp:5075, 5090, 5111, 5310  （Main::iteration 每帧）
//   scene/main/scene_tree.cpp:659, 716, 723
```

**这是整个架构的地基**：IO 线程只做 `push_callablep`，
主线程在 `Main::iteration()` 里自动 flush 执行。我们不需要自己造事件循环，
也不会写错线程亲和。

### 请求生命周期（`thread=main` 的工具）

```
agent            IO 线程                          主线程（Main::iteration）
  │                 │                                  │
  │─request(WS)────▶│                                  │
  │                 │ 1. 解帧→JSON→Variant             │
  │                 │ 2. 查 session、能力位（纯数据）   │
  │                 │ 3. 建 PendingCall{seq,deadline}   │
  │                 │ 4. push_callablep ──────────────▶│
  │                 │    （立刻返回，不阻塞）           │ 5. flush 时执行
  │                 │                                  │ 6. 校验句柄/能力
  │                 │                                  │ 7. 执行工具
  │                 │                                  │ 8. 结果写 CompletionTable
  │                 │◀── Semaphore.post() ─────────────│    (mutex + 信号量)
  │                 │ 9. 取出结果，序列化              │
  │◀─response───────│10. 写 socket                      │
```

要点：

- **不阻塞 IO 线程等结果**。IO 线程在 `Semaphore::wait_timeout_ms(0)` 式的循环里
  既处理 socket 又排空完成表（用 1 ms 级超时；对 `trip_us` 预算 3 ms 完全够）。
- **不阻塞主线程等网络**。主线程只执行"已经把参数拿在手里"的调用。
- 超时由 `PendingCall.deadline` 判定，超时回 `-32001 timeout`，结果若晚到直接丢弃。
- 取消：客户端发 `$/cancel(seq)`，IO 线程置标志；长任务在分片边界检查。

### M4 落地契约：从"主线程帧泵"切到 IO 线程

上面的图是**目标态**，不是现状。M1–M3 的实现是它的退化版：**一切都在主线程**，
`scons` 每帧调一次 `WSServer::poll(budget_us)`，里面 accept + 轮询每个 peer +
解帧 + 分发 + 写回，全部同步完成。

这个退化版是故意的（先用最简单的东西把协议跑通），代价已实测：
`trip_us` p50 = 7.482 ms、p99 = 25.4 ms（`docs/08` §2.1），而引擎真正执行工具
只花 31 µs。**99% 的时间在等主线程下一次 poll**（编辑器约 60 fps，请求随机到达
平均等半帧 ≈ 8 ms）。优化 C++ 热路径不可能把 7.5 ms 降下来，唯一解法是这一节。

切换后的分工：

| 谁 | 做什么 | 不许做什么 |
|---|---|---|
| IO 线程 | `TCPServer::take_connection`、`WebSocketPeer::poll/accept_stream/send_text/close`、解帧 JSON→`Dictionary` | 碰任何 `Object`、`Node`、`ClassDB`；调 `handler->on_message` |
| 主线程 | 执行 `handler->on_message`（全部工具逻辑）、序列化响应 | 碰 socket；`WebSocketPeer` 的任何方法 |

三条数据结构（都在 `io/` 内部，不外泄）：

1. **inbox（IO→主）** 不自己实现，用 `MessageQueue::push_callablep`。IO 线程
   解出一帧就投递一次，主线程在 `Main::iteration` 里自动 flush。**不要**在主线程
   再写一个 `for (;;) { drain(); }` 的轮询——那就是把帧泵换个名字。
2. **outbox（主→IO）** `Mutex` + `Vector<OutMsg{peer_id, json}>`。主线程执行完
   一次调用就 push 一条，IO 线程每轮排空。**outbox 必须无界但计数**：
   满了丢消息等于让 agent 卡死等一个永不到来的响应，比内存涨更糟。
3. **close 请求** 也走 outbox（`OutMsg.kind = Close`），不要在别的线程直接
   `close()`——关闭码要按顺序写出去，混着写会截断上一条响应。

#### 独占所有权（这条错了不是慢，是随机内存破坏）

**上游没有任何先例**：`modules/websocket/` 全目录 grep `Thread|Mutex` 零命中，
`WebSocketMultiplayerPeer` 与 `RemoteDebuggerPeerWebSocket` 都在主线程轮询。
`wslay` 的每连接状态也没有锁。所以把 `WebSocketPeer` 放到别的线程，安全性
**只能靠约定**：

> 一个 `WebSocketPeer` 实例从 `accept_stream()` 那一刻起，**只由 IO 线程**
> 调用它的任何方法；主线程永远不碰它，只通过 inbox 拿到已经拷出来的
> `Dictionary`。跨线程传递的只有值类型（`Dictionary`/`Array`/`String`），
> 它们的引用计数是原子的。

违反这条不会有编译错误、不会有断言，只会在运行几十分钟后随机崩。所以：
`io/README.md` 顶部要写这一段；`WSServer::Peer` 结构体里加
`Thread::ID owner_thread` 字段，所有 peer 方法入口加
`DEV_ASSERT(Thread::get_caller_id() == owner_thread)`（`dev_build=yes` 才编，
发布版无开销）。

#### 开关与回退（A/B 量出来才有说服力）

两个启动参数：`--agent-io-thread`（开）、`--agent-no-io-thread`（关）。
**默认开**（2026-11-16 翻的）。这不是"更好所以直接上"：先按可量的标准写了
"p50 从 7.5 ms 降到 ≤ 3 ms 才翻默认值"，测出来 p50 = 1.993 ms 才翻。

为什么还留一个关掉它的开关：线程调度是平台相关的，某个平台或某个杀软/显卡
驱动钩子上出问题时，用户必须能不重编引擎就退回每帧 pump；另外 A/B 基准要
在同一份二进制上跑两档，也只能靠显式参数。

#### 实测结果（已经是跑出来的数字，不是预期）

三次 `bench_rtt.py --ab --ab-rounds N` 的真机结果（1000 节点夹具、300 样本 / 30 热身）：

| 运行 | 关 IO 线程 p50 | 开 IO 线程 p50 | 变化 |
|---|---|---|---|
| ① | 10.837 ms | **0.816 ms** | −92.5% |
| ② | 6.978 ms | **6.023 ms** | −13.7% |
| ③ | 6.996 ms | **4.637 ms** | −33.7% |

**结论（好的部分）**：方向一致，三次都是开 IO 线程更快，最好一次进到 0.816 ms。

**结论（不能吹的部分，这三条同样重要）**：

1. **`p50 ≤ 3 ms` 的验收线还没达标**，最好的一次是 4.637 ms。帧地板还在：
   `platform/windows/os_windows.cpp` 的 `add_frame_delay()` 在 headless
   （`p_can_draw=false`）下无条件睡 `low_processor_mode_sleep_usec`（默认 6900 µs）。
   搬线程能去掉"多等一帧边界"，去不掉"这一帧本来就要睡"。
2. **不能宣称尾部改善**：三次的 p95/p99 分别是"持平 / 变好 / 变差"各一次。第 ③ 次
   开线程档的引擎自报每帧预算 p99 从 127 µs 跳到 **1023 µs**（8 倍）——IO 线程攒批
   交主线程，主线程瞬时占用更尖，这是"搬线程"的固有代价，不是 bug。
3. **同二进制两次跑差 7 倍幅度**（第 ① 次赶上机器上还有并发编译）。所以
   **跑 A/B 的硬前提是机器上没有别的构建任务**，这是这套测量最大的方法学风险，
   比代码本身更容易骗人。

**要真进 ≤3 ms，下一步不是继续搬代码**，而是让 `thread=any` 的只读元信息方法
（`agent.stats`、`tools.list`、`tools.schema`）直接在 IO 线程执行，绕开帧地板。
这件事后来做成了（`dispatch/dispatcher_fastpath.cpp`），于是有了下面第四次测量。

#### 第四次实测：翻了默认值的那一次（快路径接上之后）

`python benchmarks/bench_rtt.py --io-thread both --ab-rounds 3 --samples 300 --warmup 30 --start`
（安静机器、同一二进制、交替取样后池化、不过滤慢样本，每档 900 个有效样本）：

| 指标 | 关 IO 线程 | 开 IO 线程 | 变化 |
|---|---|---|---|
| p50 | 6.977 ms | **1.993 ms** | 3.50× |
| p95 | 8.312 ms | **2.198 ms** | 3.78× |
| p99 | 14.016 ms | **2.590 ms** | 5.41× |
| max | 33.769 ms | **3.031 ms** | 11.14× |
| 引擎自报每帧 p50 | 63 µs | **31 µs** | 2.03× |
| 引擎自报每帧 p99 | 255 µs | **63 µs** | 4.05× |

**p50 ≤ 3 ms 达成** → `--agent-io-thread` 从这一版起默认开。
与第三次（4.637 ms）的差别不是"机器变快了"，而是快路径接上了：`agent.stats`
这类 `thread=any` 方法不再回主线程排队，直接在 IO 线程渲染。

翻默认值之后又跑了一遍两档回归（M1 244 条 / M3 126 条，各 0 失败），
并用 `fastpath.served_by` 与 `io.io_thread` 两个字段确认两档真的不同配置。

#### 关闭顺序（写错会崩在退出时）

```
AgentHost 析构
  ├─ ws->request_stop()        // 置原子标志 + Semaphore.post 唤醒
  ├─ ws->wait_for_stop()       // thread->wait_to_finish()，必须等到真退出
  ├─ dispatcher->on_peer_gone(所有 peer)   // 让 dispatch 清 session
  └─ ws.reset()                // 析构时才 free WebSocketPeer，且仍在主线程
```

**不能先 free peer 再停线程**：IO 线程可能正握着它调 `poll()`。
也不能在 IO 线程里 free（`RefCounted` 的析构会碰单例，比如 `WSLPeer` 里的
内存分配器路径）。

#### 这一节要交付的统计字段

`agent.stats` 与 `engine.stats` 都报同一个 `io` 字典（都来自
`WSServer::get_stats()`，通过 `Dispatcher::set_transport_stats()` 注入）：

`io_thread`（bool，当前是否真跑在独立线程）、`inbox_depth`、`outbox_depth`、
`frames_decoded`（IO 线程解码计数）、`decode_us_p50` / `decode_us_p99`、
`io_loops`、`inbox_dropped`。

没有这些，"IO 线程到底有没有生效"只能靠信。两个面报同一份的原因：agent 自己
看 `agent.stats`，运维脚本看 `engine.stats` 工具，两边数字不一致时没人知道该信谁。
快路径渲染的那一份也走同一个注入点，所以两份连键序都一致。

### 线程亲和标注

每个工具必须声明 `thread`：

| 值 | 含义 | 例子 |
|---|---|---|
| `main` | 必须主线程（默认） | 创建节点、改属性、撤销 |
| `any` | 内部已加锁，任意线程 | `agent.stats`、`tools.list` |
| `worker` | 可在 worker 池并行 | `engine.classdb.describe`、`fs.read` |

**默认 `main`**——写错了最多慢，不会崩。反过来会崩。

## 4. 句柄模型（agent 最危险的地方）

问题：agent 在两次调用之间，可能删掉了上次返回的节点。裸指针必崩。

答案：**引擎已经给了我们安全的句柄**。

```cpp
// core/object/object_id.h:41  —— slot + validator 打包成 uint64
// core/object/object.h:916    —— Object::get_instance(ObjectID) 校验 validator
Object *obj = Object::get_instance(id);
if (!obj) { return error("stale_handle"); }   // 对象已释放，安全失败
```

`get_instance` 内部用 spinlock + validator 比对，**线程安全**，
validator 在对象释放后递增 → 旧 ID 永远查不到。这就是我们要的"代际检查"，
不用自己实现，也不会有 ABA 问题。

两类句柄，语义不同：

| 类型 | 句柄 | 生命周期 | 释放 |
|---|---|---|---|
| **Node / 非引用计数 Object** | `ObjectID`（int64） | 归场景树/编辑器所有 | 不需要 agent 管；失效自动报 `stale_handle` |
| **Resource（引用计数）** | **租约 id**（session 内递增） | 会话持有 `Ref<Resource>` | `resource.release(lease_id)`，会话结束全释放 |

为什么 Resource 要用租约？因为如果只给 `ObjectID`，我们手上没有 `Ref`，
资源可能被引擎回收，agent 下次拿 ID 就查不到了——语义上是"我给你的东西凭空没了"。
租约 = 我们替 agent 持有引用，直到它说不要了。**上限 4096 个，LRU 淘汰。**

## 5. 工具三档（详见 06）

| 档 | 名字 | 例子 | 能力要求 | 谁用 |
|---|---|---|---|---|
| T1 | 策展工具 | `scene.node.create`、`editor.undo` | 各自声明 | 99% 的日常 |
| T2 | 反射桥 | `engine.classdb.call(class, method, args)` | `engine.reflect.call` | 逃生口 |
| T3 | 脚本执行 | `script.eval(gdscript)` | `engine.script` | 最后手段 |

T2 是关键设计：**不写 9,838 个工具，只写 1 个能调 9,838 个方法的工具**，
外加 1 个能导出它们的 `engine.classdb.describe`（只需 `engine.read`）。
剩下 99 个 T1 工具负责"常用路径好用"——注意这是 v1 目标数，
`specs/tools/*.toml` 当前已登记 78 个工具（`scene.*` 18、`resource.*` 12、`editor_ui.*` 25、`runtime.*` 6、
`logs.*` 2、`script.*` 4、`animation.*` 3、`tilemap.*` / `gridmap.*` 4、`audio.*` 2、`material.*` 2，
外加 `editor.*` / `engine.*` / `fs.*` / `render.*` 的跨文件工具），**全部已实现**。
其中 11 个是 T3 危险工具（`editor_ui.*` 6 个：4 个输入注入 + `dialog.accept` + `control.press`，
外加 `engine.classdb.create`、`fs.delete`、`engine.settings.set`、`editor.run.scene`、`engine.quit`、
`engine.script.eval`），只在 `--agent-allow-danger` 下可见；`engine.classdb.call` / `set` 只在 full 档。
输入注入曾"按设计不实现"（顾虑见 docs/14：按下不配对抬起会让真实左键一直呈按下态；
同参数不同时刻命中不同物体），后来以 dry_run + 确认门约束落地，T3 套件专门验这些边界。

所以真机 `tool_count` 在 `--agent-write` 下是 **60**，只读档是 **28**，危险档是 **72**（full 档编辑器 74）。
规格 78 个 = 实现 78 个，危险档可见 72 个——三个数不要混着引用；**任何"有哪些工具"的结论必须回到
`specs/tools/*.toml` 或真机 `tools.list`**。

**`tools.batch` 住在 `dispatch/dispatcher_batch.cpp`**，与 `dispatch/dispatcher_tools_call.cpp` 平级。
它不自己执行工具，而是**按名字复跑整条 `tools.call` 路径**（含信封参数、确认门、撤销登记）——
只有这样才能让批内调用与单次调用共享同一套语义；回滚同理，走 `editor.undo` 工具而不是直连撤销服务。

> 一个曾经踩过的坑：`editor_ui.dialog.cancel` 最初写的能力位是危险位 `editor.ui.dialog`，
> 而我们的启动档（只读 7 + 写入 8 = 15）里没有危险位 → 这个工具**永久不可见**，规格里挂着
> 一条永远做不到的条目。已改成 `editor.ui.write`（点"取消"永远是最保守的选择，危险的是"确定"）。

### 游戏进程里隐藏全部 `editor.*` 能力位

`_is_visible()` 除了能力位与撤销栈两道门槛，还有第三道：**能力位以 `editor.` 开头且
当前进程不是编辑器（`Engine::is_editor_hint()` 为假）时一律隐藏**。

原因是 2026-11-18 那次 0xC0000005：`TOOLS_ENABLED` 是编译期开关，`--editor` 是运行期
开关。带 `/DTOOLS_ENABLED` 编译的二进制在游戏进程里也注册了编辑器类型，
`EditorInterface::get_singleton()` **非空**，但它的每个转发方法都是
`EditorNode::get_singleton()->…` 裸解引用，而 `EditorNode` 只在编辑器启动分支里创建。
所以"看得见但一碰就崩"。隐藏优于报错：`tools.list` 是 agent 推断能力边界的唯一来源，
漏一个它就会去调。

结果（真机实测）：游戏模式只读档 21 个工具、写档 32 个，全是 `scene.*` / `animation.*` / `tilemap.*` /
`gridmap.*` / `resource.*` / `fs.*` / `engine.*` / `render.*` / `logs.*` / `script.*` / `audio.*`
（外加 runtime 的三个读侧工具）；`editor.ui.*`、`editor.scene`、`editor.select`、
`editor.undo` 一个都不出现。依赖撤销栈的写工具（`scene.node.create` 等）由第二道门槛
（`is_undo_available()`）自动降级——游戏进程里没有 `EditorUndoRedoManager`。

回归：`tests/integration/test_game_mode.py`（`run_engine.py --tests game`）。

### 运行时闭环：`runtime` 命名空间（只在游戏进程）

改了场景之后，"它跑起来到底对不对"不能靠 agent 自己猜。`runtime` 八个工具给的是**运行时自证**：

| 工具 | 能力位 | 做什么 |
|---|---|---|
| `runtime.state.get` | `scene.read` | 读帧号/时间缩放/是否冻结/是否暂停/主场景，以及任意节点的实时属性（默认只回非默认值） |
| `runtime.action.list` | `engine.read` | 列出 `InputMap` 里所有动作名（注入前先查名字，避免拼错） |
| `audio.bus.list` | `engine.read` | 列 `AudioServer` 总线（名字、索引、音量、静音、solo） |
| `runtime.time.set` | `engine.control` | 缩放/冻结时钟（`dry_run` 先看 would-be 值） |
| `runtime.step` | `engine.control` | 帧门控异步步进：解冻跑 N 帧后重新冻结，进度走 `task.*` |
| `runtime.action.press` | `input` | 按下一个动作并按给定强度保持 |
| `runtime.action.release` | `input` | 松开动作 |
| `audio.bus.set` | `scene.write` | 改总线 `volume_db` / `mute`（`undo=false`） |

**不新增能力位**：读侧复用 `scene.read` / `engine.read`，控制复用 `engine.control`，注入复用 `input`
（后两个本来就在危险档里）。

**第三道门槛的第二个用途**：`runtime` 里能力位是 `engine.control` 或 `input` 的四个工具，在**编辑器进程**
里隐藏。理由与 `editor.*` 是同一类：冻结编辑器自己的 `SceneTree`、给编辑器注入输入，会破坏编辑器状态，
是事实层不可用而不是策略限制。读侧三个在两种进程都可见。

**为什么没有"步进 N 帧"**：同步工具在某一帧里执行，没法在同一帧内等 N 帧；真要分帧推进得走 M4 的
任务队列（另立一批），不能假装同步工具能阻塞。

回归：`tests/integration/test_runtime.py`（`run_engine.py --tests runtime`，游戏模式 + `--agent-allow-danger`，
专用夹具 `tests/fixtures_runtime/` 里 `main.gd` 在 `_process` 里累计 `frames`/`elapsed`/`press_count`）。


## 6. 生命周期挂载

### runtime（游戏运行 / headless）
```cpp
// register_types.cpp
void initialize_agenthost_module(ModuleInitializationLevel p_level) {
    if (p_level != MODULE_INITIALIZATION_LEVEL_SCENE) return;
    GDREGISTER_CLASS(AgentHost);
    agent_host = memnew(AgentHost);
    Engine::get_singleton()->add_singleton(
        Engine::Singleton("AgentHost", agent_host, "AgentHost"));   // engine.h:162
}
```
每帧泵：`AgentHost` 自己挂到 `SceneTree` 上（`SceneTree::get_root()` 加子节点，
`NOTIFICATION_PROCESS`/`NOTIFICATION_INTERNAL_PROCESS`）→ 或者更省：
全部走 `MessageQueue::push_callablep` 到自身，靠引擎 flush 驱动，**零额外节点**。

**选定：走 MessageQueue，不加节点。** 理由：加节点会进场景树、影响序列化、
在 `--headless --script` 模式下未必有 SceneTree。

### editor
```cpp
// 沿用 modules/gltf/register_types.cpp:151,160 的成熟做法
EditorPlugins::add_by_type<AgentEditorPlugin>();
EditorNode::add_init_callback(_editor_init);   // 拿到 EditorNode 后再起服务
```
编辑器插件的价值：拿到 `EditorInterface`、`EditorUndoRedoManager`、
以及场景/选择变更事件。

两种构建共用同一套 `agenthost` 核心；`editor/` 子目录只在 `target=editor` 编译
（`SCsub` 里用 `env.editor_build` 判断）。

## 7. 事件流（引擎 → agent）

引擎里发生的事要能推给 agent：节点增删、文件变更、选择变化、引擎状态、日志、任务进度。

- 实现：`AgentEventBus` 订阅引擎信号 → 转成 JSON-RPC **通知**
  （`scene.changed` / `scene.file_changed` / `editor.selection_changed` / `log` / `task.*` 等 9 个，见 05 §10）
- **环形缓冲 4096 条 + 单调序号**：设计目标；`resume_from_seq` 补发**尚未进入 `specs/protocol.toml`**，
  M0 阶段重连后全量拉状态
- 背压：慢客户端 → 丢弃"高频低价值"事件（`log` 可限量、`task.progress` 可合并），保留"变更类"事件

事件不是轮询出来的。轮询（agent 反复问"变了吗"）是性能和正确的双重灾难。

## 8. 每帧预算（决策依据）

| 阶段 | 预算 | 说明 |
|---|---|---|
| IO 线程读+解帧 | ≤ 200 µs/请求 | 不含大二进制 |
| 主线程 flush+执行 | ≤ 250 µs/请求 | `thread=main` 的工具自身工作量另算 |
| 全链路 `trip_us` | p50 ≤ 3 ms，p99 ≤ 10 ms | localhost |
| 长任务分片 | 每帧 ≤ 4 ms | 超了必须 `yield`，否则掉帧 |

超预算的处理写在 [08-performance.md](08-performance.md)。

## 9. 为什么不把这些放进控制面

一句话：**控制面看不到引擎内部，只能看字符串。**
撤销事务、句柄校验、线程编组、每帧预算——全部依赖引擎内部状态，
放在进程外就只能靠"猜"，那就是现在所有外部工具的通病。

## 10. 编辑器内面板（agent 在 Godot 里的可见位置）

模块除了网络端点，还在编辑器里注册一个 dock：

```
右下角 dock 区 → 标签 "Agent"（AgentDock，编辑器构建才有）
  ● 监听 127.0.0.1:<port> · <档位>     ← 端点与启动档，一眼看出 agent 在不在
  能力位 N · 工具 M · 连接 K           ← 客户端能看见多少东西
  请求 N · 错误 M · 事件发出 N · 丢弃 M
  [复制地址]                           ← 把 ws://127.0.0.1:port 复制走
  ─── 任务（模型在引擎进程内跑）───
  [让它做点什么… 例如：在 Main 下加一个名叫 Crate 的盒子] [发送]
  [ ] 允许危险工具（T3）                ← 勾了才会把危险档交给模型
  ○ 空闲 / ● 运行中 step 3/12 / ✕ 失败  ← 循环状态
  对话区                                ← transcript（模型说的话 + 工具调用结果）
  ─────────────────────────────
  最近调用 时间 / 工具 / 结果           ← 最近 24 条（环形缓冲 64）
  事件流（合并前）                      ← 最近 24 条，合并之前的原始条目
```

**设计上它什么都不认识。** `AgentDock::refresh(const Dictionary &)` 只吃一个
快照字典，里面没有 `Dispatcher*`、没有 `EventHub*`、没有任何 `agenthost::` 类型。
所以：

- dock 不持有后端指针 → `AgentHost` 析构后它只是停止更新，没有悬空风险；
- 面板永远显示不了后端没暴露的数据（"面板没显示"＝后端确实没记录）；
- 数据来源是两个环形缓冲：`Dispatcher::get_recent_calls()`（含失败的调用，
  带错误码）与 `EventHub::get_recent_events()`（合并**之前**的原始条目，
  所以能看见 3 条 log 而 `scene.changed` 只出现在一帧里）。

**它现在也是对话入口**：输入框那条线往下走的是**引擎内 LLM 循环**
（`dispatch/dispatcher_llm.cpp` + `dispatch/llm_stream.cpp`，协议见 docs/05 §6.1），
这是 `agenthost` 里唯一允许出现 HTTP/LLM/密钥逻辑的地方（AGENTS §2.3、ADR 0007）：
面板 `emit_signal("llm_submit", prompt, allow_danger)` → runtime 调
`Dispatcher::llm_start(prompt, Dispatcher::kPanelPeerId, allow_danger)` → 每帧
`llm_tick()` 推一步 HTTP/SSE → 模型点名的工具走和外部客户端**完全同一条**
`_method_tools_call` 路径（能力位、dry_run、确认门、撤销栈一项不少）→ 结果回喂
直到模型不再调工具。危险工具由循环自己 `_issue_confirm` 签字，前提是勾了危险授权。

**面板仍然不认识后端**：`AgentDock::refresh(Dictionary)` 只吃快照，LLM 那部分也是
`snap["llm"] = dispatcher->llm_snapshot(32)`。所以它没有"自己的 agent"，只是同一台
引擎里那个循环的一块眼镜。真正的外部入口依旧是 WebSocket 端点（`agentctl` /
`agenthost-mcp` / 自写客户端），面板不独占、也不代理。

**开关**：面板始终注册（编辑器构建），但只在带 `--agent-port` 启动时才有内容；
不带端口时它显示"未监听"，这正是出问题时要看的第一个信号。

**刷新节奏**：`_on_process_frame()` 每 30 帧（约 0.5 s）调一次 `refresh`，
且只在 `call_seq` / `event_seq` / `run_id` / transcript 长度 / `running` 变化时重建控件
——静止时零分配。

**LLM 配置住哪**：`EditorSettings` 的 `agenthost/llm/{endpoint,model,api_key,max_steps,
max_tokens,timeout_sec}`。写盘由 runtime 做（`dispatch/` 的 forbidden 里有 editor，
它碰不到 `EditorSettings`），30 帧后落盘一次。**api_key 是明文的**，在用户级
`editor_settings-4.8.tres` 里——不进仓库、不进 dist，但本机其他程序读得到。
`agent.llm.state` 的回包只给 `api_key_set` 布尔值，永不回显明文。
