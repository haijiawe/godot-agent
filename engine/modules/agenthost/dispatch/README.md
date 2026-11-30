<!--
dir
purpose: 工具注册表、按名分发、批处理、取消、异步任务与每帧预算
owner: engine
layer: 2
depends: [protocol, handle, metrics, event]
forbidden: [io, editor]
-->
# engine/modules/agenthost/dispatch/ — 分发器

把"一帧里该执行哪些请求、按什么顺序、超时怎么办"这三件事收在一个地方。
`io/` 只负责把字节变成 `Dictionary`，`tools/` 只负责"给我参数我还你结果"，
中间的调度全在这里。

## 文件

| 文件 | 内容 |
|---|---|
| `tool_registry.h/.cpp` | `ToolDef` / `ParamSpec` 的静态声明表、参数校验、JSON Schema 生成 |
| `dispatcher.h/.cpp` | `agenthost::RpcHandler` 的实现：握手、会话、入队、每帧执行、路由、`tools.*`、`$/cancel`、`$/progress` |
| `dispatcher_events.cpp` | 事件订阅那几条方法（`agent.subscribe` / `agent.unsubscribe` + 共用校验与回包 helper） |
| `dispatcher_fastpath.cpp` | `thread=any` 方法的快路径：预渲染快照、IO 线程直接回包（见下文"快路径"） |
| `dispatcher_cancel.cpp` | `$/cancel`、`$/progress` 与取消上下文（三档失败模式：还在队列里 / 已经在跑 / id 不存在） |
| `dispatcher_tools_call.cpp` | `tools.call` 与确认门（签发、校验、一次性消耗 `confirm_token`） |
| `dispatcher_batch.cpp` | `tools.batch`：串行执行多条调用（fail-fast），并按需把已生效的步骤退回撤销栈 |
| `dispatcher_llm.cpp` | 引擎内 LLM 循环：工具表→模型、执行工具调用、每帧推一步（见下文"引擎内 LLM"） |
| `llm_stream.h` / `.cpp` | 非阻塞 HTTPS + SSE 客户端：`begin` / `poll` / `take_deltas`，把字节流解成正文增量与工具调用分片 |
| `llm_protocol.h` / `.cpp` | 纯函数：拼 OpenAI 请求体、按 `index` 拼工具调用分片、把工具结果包成 `tool` 消息（拆 `tools.call` 信封；文本截 6000 字符，截图转 `image_url` 内容块） |
| `dispatcher_internal.h` | 只有 `dispatch/` 内部 include 的共享小工具：FNV-1a、`hex8`、确认门常量 |

`dispatcher_tools_call.cpp` 里放确认门，是因为确认门只在这条路径上被消费：token 由
这里签发、也由这里校验与消耗。拆到两个文件就会出现"签发了没人校验"这类要读两个
文件才能发现的 bug。`dispatcher_internal.h` 存在也是同一个理由的反面：FNV-1a 同时
给 etag 与确认门指纹用，各写一份的话，"参数变了却复用旧 token"只会在改一边时暴露。

`dispatcher_events.cpp` 单独一文件不是因为行数，而是因为它的失败模式与 RPC 主干
不同：有三档错误分类（名字不认识 / 订阅了但没有采集源 / 参数硬错误），而主干只有
成功/失败两档；`hub_` 没注入时整块要能退化成 `-32009` 而不影响其余方法。

`dispatcher_fastpath.cpp` 单独一文件是因为它有**一条别的文件都不能违反的规矩**：
跨线程那份数据里只许出现 `std::string` 与紧凑标量，一个 `Variant`/`String`/`Dictionary`
都不许进去（4.4+ 的 RefCounted 引用计数不是原子的）。把这条规矩连同实现关在
一个文件里，比散在主文件各处更容易守住。

## 引擎内 LLM

`dispatcher_llm.cpp` 把"模型 → 工具 → 模型"这一圈跑在编辑器进程里，入口是
`agent.llm.*` 四条 RPC 以及编辑器面板的输入框（两条通路最终都调同一个
`llm_start()`）。

为什么不放在 `llm/`：执行工具需要 `_method_tools_call`（会做参数校验、能力位
检查、确认门、撤销记账），还需要一个 `Session` 来承载能力位。`llm/` 是 layer 1
的纯逻辑层，拿不到这些。

为什么每帧推一步而不是一次跑完：一次模型调用几秒到几十秒，在主线程阻塞会把
编辑器冻住。`llm_start()` 立刻返回 `run_id`，之后 `Dispatcher::on_frame()`
每帧调一次 `llm_tick()`，进展靠 `llm_snapshot()` 或 `agent.llm.state` 查。

确认门在危险档下由循环自己签字：拿到 `ConfirmationRequired` 之后调

**为什么 `llm_stream` / `llm_protocol` 也放在 `dispatch/` 而不是单独的 `llm/`**：
它们只被这里用，而 `engine/modules/agenthost` 的直接子项已到布局规则的上限（15），
再开一个目录就得为凑宽度而搬动别的目录。两者都不 include 本模块任何其它目录
（`dispatch/README.md` 的 forbidden 里已经包含 `editor` 与 `io`），所以放在这里
不会把它们和 `dispatch/` 的其余部分绑在一起。
`_issue_confirm()` 拿 token，再带 `params.confirm` 重试一次。**不提供"跳过确认门"
的旁路**——那样门的适用条件会随时间漂移，而这条路径只是少了一次人工点击。

## 线程模型（这是本目录最重要的约束）

```
IO 线程                          主线程（每帧）
─────────                        ──────────────
收到帧 → on_message()             on_frame(budget_us)
  只做帧结构校验 + 入队             按预算出队 → 执行工具 → 经 RpcSink 回包
  不碰任何引擎 API                 不碰 socket 写（交给 sink）
```

**为什么 `on_message` 绝不执行引擎 API**：`SceneTree`、`Node`、`EditorInterface`
都只能在主线程访问。从 IO 线程直接读场景树，读到的是主线程正在改的树——
这是数据竞争，不是概率问题而是时间问题（docs/04 §3）。

**例外：内联模式。** `sink_ == nullptr` 时 `on_message` 直接执行并返回响应字典。
这条路只给单测和 `--headless` 自检用，因为它绕过线程边界。生产路径一定先
`set_sink()`。

## 快路径：`thread = "any"`（M4）

上面那张线程图有个前提叫"每帧"。headless 编辑器每帧无条件睡
`low_processor_mode_sleep_usec`（`platform/windows/os_windows.cpp`，默认 ~6.9 ms），
于是**一条只读元信息请求平均要等半帧**：实测 RTT p50 = 7.482 ms，而引擎真正花在
工具上的时间只有 31 µs。这不是算法慢，是排队慢——在主线程上优化代码永远到不了
`p50 ≤ 3 ms`。

所以把"根本不碰引擎状态"的方法整条搬到 IO 线程：

```
IO 线程                                        主线程
────────                                       ──────
解析出帧
  → is_thread_agnostic_method(method)?
     ├─ 是 → try_handle_off_main_thread()        （不参与）
     │        读快照 → 拼字符串 → sink 直接发
     └─ 否 → push_callablep 进 MessageQueue  → on_message()
```

**可以标 any 的三条**（`specs/protocol.toml` 里 `thread = "any"`）：
`agent.stats`、`tools.list`、`tools.schema`。判据三条全满足才行：
不碰 SceneTree/Node/Resource/EditorInterface/任何引擎全局状态、数据全来自本进程
内存、返回内容不依赖当前帧。

`tools.call` 永远是 `main`：工具函数就是去改引擎的。`engine.info`/`engine.stats`
这两个**工具**也永远不能进 any 档——它们会读 `AgentHost` 单例（线程不安全）。

### 快照为什么是预渲染的字符串

`tools.list` 的 params 档要遍历 108 个工具、每个都建 `Dictionary`，几百微秒起步，
每次现算就把快路径的收益吃光了。所以在两个时刻预渲染成 JSON 文本存起来：

1. 握手成功（能力位定下来了，可见工具集定下来了）；
2. `is_undo_available()` 发生变化（它是可见性的第二道门槛，一变就有一批工具
   进出 `tools.list`）。

存的是 `std::string` 不是 `String`：RefCounted 引用计数非原子，两个线程同时拷贝
同一个 `String` 会把计数器踩坏——这类 bug 表现为偶发崩溃/泄漏，CI 里几乎抓不到。
IO 线程只做字符串拼接，一次 `Variant` 都不碰。

代价是每个 peer 一份快照（约几十 KB）+ 一把短锁（取 `shared_ptr` 指针，~50 ns）。
断连即擦（`_drop_session` → `_fast_remove_snapshot`），否则 peer_id 复用时新会话
会拿到旧会话的工具集，那就是越权可见。

### 接线的位置（io/ 侧，不属于本目录）

`protocol/rpc_seam.h` 的 `RpcHandler` 没有"IO 线程入口"，所以真正接上需要在
`io/ws_server.cpp` 的 `_io_decode_and_post()` 里加两行（在 `push_callablep`
**之前**）：

```cpp
String fast_json;
if (handler != nullptr && handler_off_thread_ != nullptr &&
        handler_off_thread_(p_peer->id, parsed.raw, fast_json)) {
    if (!fast_json.is_empty()) {
        _enqueue_out(p_peer, fast_json, /*text=*/true);
    }
    return;
}
```

`handler_off_thread_` 的类型是 `std::function<bool(int, const Dictionary &, String &)>`
（或同形的函数指针 + ctx），由 `WSServer::set_handler_off_thread()` 从
runtime 注入（`dispatcher` 本身就有 `try_handle_off_main_thread`）。
**这条接线没做之前，快路径代码不会被执行**——它只是"能力已就绪、开关未合"。
是否合上由 `--agent-io-thread` 与基准数据决定（docs/08 §2.1）。

## 每帧预算

`on_frame(budget_us)` 在**执行每个请求之前**检查预算，而不是执行完再看：
宁可这一帧少做一个请求，也不要做过一个之后才超预算。默认 4000µs
（`specs/capabilities.toml [quotas].main_thread_budget_us_per_frame`）。
剩余请求留在队列里，下一帧继续。

队列用"头指针 + 定期整体前移"（`_compact_queue`，队头积压到 128 才搬），
避免每条请求都 O(n) 搬移整个队列。

## 参数校验只做一次

`ToolRegistry::validate_args` 是**唯一**的校验点，工具实现里不再重复检查
类型/范围/必填。它同时负责：

1. 填默认值（工具的 `get("x", 默认)` 写法会让 schema 里报的默认值和实际行为分叉）；
2. 拒绝未知参数（额外参数几乎总是 agent 拼错名字，例如 `dryRun`；
   静默忽略会让它以为 `dry_run` 生效了）；
3. `null_means_absent = true`：显式 `null` 等同于没传（`specs/protocol.toml [params]`）。

**超界一律拒绝**（`out_of_range = "reject"`），只有 `limit` 例外：夹到上限并
通过 `ToolContext::args_clamped` 告诉工具实现置 `truncated = true`。
理由见 `specs/protocol.toml [params]` 的注释——静默夹取会让 agent 以为自己
看到了完整场景树，后续判断会连错一串。

## tools.list 的三档 detail

| `detail` | `result.tools` 形状 |
|---|---|
| 缺省 / `"params"` | 对象数组，字段见下（agent 握完手第一件事就要它） |
| `"names"` | 字符串数组，最省带宽，只够确认某工具在不在 |
| `"schema"` | 与 `params` 同形；`schema` 字段按契约允许暂时省略（完整 schema 走 `tools.schema`） |

**默认是 `params` 而不是 `names`**：agent 握手后的第一个问题永远是
"我能调什么、要传什么"。只给名字它还得再问一次，而这一轮往返几乎每次会话都发生。

`params` 档每项：

```json
{
  "name": "scene.tree.get",
  "summary": "读取场景树结构…",
  "capability": "scene.read",
  "tier": "T1",
  "undo": false, "dry_run": false, "async": false,
  "params": [
    { "name": "depth", "type": "int", "required": false,
      "default": 2, "description": "递归深度…", "min": 0, "max": 8 },
    { "name": "limit", "type": "int", "required": false,
      "default": 500, "clamp": true, "description": "最多返回节点数…",
      "min": 1, "max": 5000 }
  ]
}
```

键序固定为 `name, type, required, [default], [values], [clamp], description, [min], [max]`。

- `default` 只在该参数真的声明了默认值时出现（`dv_none()` 不算）。输出
  `"default": null` 会被 agent 读成"显式传 null 也能拿到这个默认值"。
- `values` 只在 `enum_values` 非空时出现，是按 `|` 切开的字符串数组、保持声明顺序
  （`["properties","methods","signals","constants","all"]`）。它和 `tools.schema` 里
  该参数的 `enum` 关键字取法逐字相同，两档不会对同一个参数给出不同说法。
  **不能省**：`"type": "enum"` 反推不出那 5 个合法词，猜错一个就是 `-32602`。
- `clamp` 只在 `clamp_high` 为真时出现，且只出 `true`（缺省即 false，输出
  `"clamp": false` 只是噪音）。它是"越界不报错、而是夹到上限"唯一的机器可读标志：
  没有它，agent 为了安全只会把 `limit` 写成 500，白白丢掉到 5000 的余量。
- `description` **总是**出现，没有说明时是空字符串：字段缺席时 agent 分不清
  "没写说明"和"这个参数不存在"。
- `min` / `max` 只对 `int` 且边界不是 `INT64_MIN` / `INT64_MAX` 时出现；
  `handle` 是引擎内部对象号，没有"合法区间"可言。
  **这条规则在 `tools.schema` 那一档必须逐字相同**：`build_tool_schema()` 里同样
  只对 `int` 输出 `minimum` / `maximum` / `x-clamps-to-maximum`。曾经漏了那里
  的类型守卫，`ParamSpec::min_value` 的初值 0 被当真，于是
  `editor_ui.main_screen.switch` 的 `name`（字符串）在 schema 里成了
  `{"type":"string","minimum":0,"maximum":0}`——`params` 档完全看不出来，
  只有拿 schema 去校验参数的客户端才会被误导。两档各写一遍判断，
  就一定会有一边忘记改。
- `tier` 原样来自 `ToolDef::tier`；为 `nullptr` 时输出空字符串，**不补假层级**——
  层级决定 agent 敢不敢直接调用它，编一个 `"T1"` 比缺字段危险得多。
- `count` 恒等于**本次返回**的 `tools` 长度（`namespace` 过滤之后）。
- `etag` 未变时只回 `{"unchanged": true, "etag": …}`，不带 `tools` / `count`：
  出现这两个字段，调用方就得再判断"是空的还是没重算"。

## 错误码不许手写

所有错误码、`error_name`、`hint`、`retry` 都来自
`protocol/errors.gen.h`（由 `tools/gen-protocol.py` 从 `specs/protocol.toml` 生成）。
本目录里没有任何 `-32xxx` 字面量——`tools/check-layout.py` 会拒绝。

## 依赖方向

`dispatch/` **不认识任何具体工具**，也不认识 `io/` 和 `runtime/`：

- 工具由 `tools/builtin/` 提供，由 `runtime/` 在初始化时
  `register_builtin_tools(dispatcher.registry())` 灌进来；
- 出站由 `RpcSink`（`protocol/rpc_seam.h`）抽象，`io/` 实现它。

所以 `dispatch/` 可以脱离引擎单独测试（内联模式），也可以脱离 socket 存在。
