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
`agenthost` 不知道 MCP、不知道 LLM、不联网（除了监听自己的端口）。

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

三条纪律：

1. **`runtime → undo`**：撤销服务是进程级单例（一个编辑器只有一个撤销栈），
   由 `AgentHost` 持有并注入。放别处就会出现"agent 建的节点在一个栈上、
   它撤的动作在另一个栈上"，用户按 Ctrl+Z 撤不动。
2. **`dispatch` 不认识 `undo/`**：dispatch 只存一个前向声明的 `UndoService*`，
   以及一个**由 runtime 算好传进来的布尔** `undo_available`。可见性判据
   （`_is_visible()`）用这个布尔，不从指针上去问 `is_available()`——否则
   dispatch 就得 include `undo/undo_seam.h`，换撤销实现会拖动分发层。
3. **`tools/` 只经 `ToolContext` 摸撤销**：工具不自己 `create_undo_service()`，
   也不 include `undo/undo_service.h`（需要 `undo/undo_seam.h` 的类型定义，
   但拿到的实例始终是 runtime 注入的那一个）。

一句话概括：**runtime 是接线工，dispatch 与 undo 互不相识，tools 通过接缝摸两端。**

## 2. 模块内部结构

**这是磁盘上真实的树**（M3 落地后，20 个工具已实现）：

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
├── tools/
│   └── builtin/                   手写工具
│       ├── scene_tools.cpp        scene.tree.get / node.get / node.find
│       ├── scene_write.cpp        create / delete / set / reparent / signal.connect
│       ├── resource_tools.cpp     resource.* / fs.* / engine.info|stats / render.screenshot
│       ├── engine_tools.cpp       engine.classdb.describe
│       ├── editor_tools.cpp       editor.undo / selection.get / scene.open
│       ├── scene_internal.h       写工具共用的小函数
│       ├── register_builtin_tools.h/.cpp
│       └── README.md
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
`specs/tools/*.toml` 当前已登记 44 个工具（`scene.*` 12、`resource.*` 8、`editor_ui.*` 24，
外加 `editor.*` / `engine.*` / `fs.*` / `render.*` 的跨文件工具）。
**其中已实现 20 个**（scene 与 resource 两组全部落地；`editor_ui.*` 的 24 个还是规格），
所以现在真机 `tool_count` 是 20 而不是 44——规格数与实现数不要混着引用。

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