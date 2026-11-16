# 17 · 事件流：9 条事件、采集源、合并与边界

一句话：事件**只回答"世界变了，该重读"，不回答"变成什么样了"**。
这是刻意设计，理由与否决的方案见 [ADR-0005](../adr/0005-event-stream-coalescing.md)。

本文是实现文档：每条事件接的哪个引擎信号、合并与丢弃的具体数字、哪些情况收不到、
出问题时看哪个字段。

---

## 1. 线上形状

服务端主动推送的**通知帧**，没有 `id`：

```json
{"jsonrpc":"2.0","method":"scene.changed",
 "params":{"added":1,"removed":0,"changed":0,"change_count":1,"seq":77}}
```

没有 `id` 是纪律不是疏忽：带了 `id` 会被客户端当成"某条请求的响应"去匹配，
而它并没有发过这条请求（`event/event_hub.cpp:635-643`）。

订阅用 `agent.subscribe`：

```json
{"method":"agent.subscribe",
 "params":{"events":["scene.changed","editor.selection_changed"],"min_interval_ms":0}}
```

回包四个字段，都值得读：

| 字段 | 含义 |
|---|---|
| `subscribed` | 真正订上的名字 |
| `ignored` | 不认识的名字（**不报错**，避免客户端一处拼错就整条订阅失败） |
| `unavailable` | 认识、但现在没有采集源 → **它永远不会来**，别等 |
| `min_interval_ms` | 实际生效的限流值（上限 60000，防客户端把自己永久静音） |

`min_interval_ms` 是**同类事件**的投递间隔下限。被它挡下的事件对那个 peer 就是丢了（计入
`rate_limited`），所以 `scene.changed` 的 `seq` 会出现跳号——这正是 `seq` 存在的意义。

---

## 2. 九条事件

字段列以 `specs/protocol.toml:303-346` 为准；"额外键"是按"只加不改"补的、
spec 里没声明但线上一定有的。

### 2.1 `scene.changed` — 结构变化

| 项 | 内容 |
|---|---|
| 字段 | `added`、`removed`、`changed`、`seq` |
| 额外键 | `change_count`（= 三者之和） |
| 信号源 | `SceneTree::node_added` / `node_removed` / `node_renamed` |
| 接线 | `event_hub.cpp:256-259` |
| 回调 | `_on_node_added` :407、`_on_node_removed` :414、`_on_node_renamed` :423 |

三个回调都先过 `_in_edited_scene()` 过滤：编辑器自己的停靠面板、检查器控件也在同一棵树里，
不过滤的话这条事件会变成每帧心跳。

- 增删节点 → `added` / `removed`。
- 改名 → `changed`（不增不减，但按路径缓存的句柄会失效，套不上 added/removed 的语义）。
- 换父 → 也走 `node_renamed`（`node.cpp:1472`）。

**一帧内所有结构改动合并成一条**，只给计数（`tick()` :675-704）。想知道具体变了什么，
去调 `scene.tree.get`。

### 2.2 `editor.selection_changed` — 选中项

| 项 | 内容 |
|---|---|
| 字段 | `nodes`（路径数组） |
| 额外键 | `count`（真实总数）、`truncated` |
| 信号源 | `EditorSelection::selection_changed`（类在 `editor/editor_data.h:278`，发射在 `:1398`） |
| 接线 | `event_hub.cpp:271` |
| 回调 | `_on_selection_changed` :440 |

两个细节：

1. **一次最多带 64 条路径**（`kMaxSelectionNodes`）。全选 5000 个节点时不把 5000 条塞进通知，
   而是给 `count=5000, truncated=true`——否则客户端会把"64 条"当成"只选了 64 个"，
   在几百节点的多选场景里得出错误结论。
2. **在信号回调里立刻把 `Node*` 转成 `String`**，绝不把指针攒到 `tick()`。
   从"选中"到"本帧 tick"之间，用户或另一条工具调用完全可能把节点删了，
   那时队列里留着的就是悬空指针（`event_hub.cpp:454-456`）。

### 2.3 `scene.file_changed` — 磁盘上的文件变了

| 项 | 内容 |
|---|---|
| 字段 | `path`、`kind`（目前只有 `"reload"`） |
| 信号源 | `EditorFileSystem::resources_reload`（`editor/editor_file_system.cpp:3724`） |
| 接线 | `event_hub.cpp:283` |

不用 `filesystem_changed`（`:3719`）：它没有参数，只能说"文件系统变了"，说不出是哪个文件。

**每帧最多 8 条**（`kMaxFileEventsPerTick`）。批量 reimport 时一次可能给出几百个路径，
逐条发等于用事件通道做全量同步；被抑制的条数不丢，计入 `file_events_suppressed`。

### 2.4 `editor.state_changed` — 切场景/切主屏/开始停止运行

| 项 | 内容 |
|---|---|
| 字段 | `open_scenes`、`main_screen`、`is_running` |
| 信号源 | `SceneTree::scene_changed`（只用来**置脏**）+ 周期采样差分 |
| 接线 | `event_hub.cpp:259`、`:432` |

主屏切换与运行状态在引擎里**没有信号**（`EditorMainScreen` 只是个 `TabContainer`，
见 `editor_main_screen.h:52-82`），只能采样。

- 采样周期 **15 帧 ≈ 250 ms**（`kStateSampleIntervalTicks`）。
- 差分方式是**把状态 stringify 成 JSON 当指纹**比较，变了才发（`tick()` :739-762）。
- 没人订阅时把指纹清空，这样重新订阅的人会立刻收到一次当前状态，
  而不是因为"和很久以前一样"被差分吃掉。

### 2.5 `engine.ready`

| 项 | 内容 |
|---|---|
| 字段 | `version`、`mode`、`port` |
| 额外键 | `info`（同一份字典原样带上） |
| 源 | 本模块自己（`notify_engine_ready`，`event_hub.cpp:772`） |

**进程生命周期内只发一次，而且如果当时没有订阅者就不置位**——把机会留给第一个订阅者。
代价：agent 在 ready 之后很久才连上来，就收不到这条（事件不重放），
它该先调一次 `agent.hello` 看引擎状态。

### 2.6 `engine.shutting_down`

| 项 | 内容 |
|---|---|
| 字段 | `reason`（正常退出时是 `"engine_exit"`） |
| 源 | 本模块自己（`notify_shutting_down`） |

**只在引擎自己正常退出时发。** `taskkill` / 崩溃不走 AgentHost 析构，收不到。
发送时会把整个队列刷完（`_flush(kMaxQueuedEvents)`），因为没有"下一帧"了。

验证这条要另起一台一次性引擎、让它自己 `--quit-after` 退——这是我们踩过的坑
（`docs/16-gotchas.md` §7.34）。

### 2.7 `log`

| 项 | 内容 |
|---|---|
| 字段 | `level`、`source`、`text` |
| 额外键 | `truncated` |
| 源 | 本模块自己（`event/engine_logger.cpp` 的旁听器 → `emit_log`） |

要 `engine.read` 能力位 + 显式订阅（日志量最大，默认不给）。

一条引擎错误会产生**两条**事件：正文 + `"   at: func (file:line)"`。
这是刻意的——上游把位置信息作为单独一行日志打印，我们不去猜格式、不合并，
只保证原文不丢。前导三空格也**不去掉**，那是上游的对齐。

### 2.8 `task.progress` / 2.9 `task.finished`

| 事件 | 字段 | 额外键 |
|---|---|---|
| `task.progress` | `id`、`done`、`total`、`phase` | — |
| `task.finished` | `id`、`ok`、`error`、`ms` | `error` 只在失败时出现 |

源是 `event/task_queue.cpp` 的**帧切片任务队列**。

不是工作线程：模块要做的事几乎全得碰 `Node*`、`EditorFileSystem`、撤销栈，只有主线程安全。
所以"异步"在这里的含义是**不阻塞单次调用返回**，活切片每帧推进一片
（`kFrameBudgetUsec = 2000`，最多 8 个任务轮流前进）。

- 提交任务时立刻发一条 `done = 0`。
- 完成时最后一条 `progress`（`done == total`）之后才是 `finished`。
- 队列上限 8 个任务，满了回 `-32013 quota_exceeded`。

目前有两个生产者：

| 工具 | 任务类型名（`phase`） | 每片做什么 |
|---|---|---|
| `resource.reimport`（`async: true`） | `resource.reimport` | 每片重导入 8 个给定路径 |
| `resource.reimport_all` | `resource.reimport_all` | 先走资源树收集全部可导入文件，再每片重导入 8 个 |

`resource.reimport_all` 存在的原因是"导入缓存看起来坏了"这种场景：真实工程动辄几千个
可导入文件，同步跑会把主线程按死几十秒，而主线程卡住时连 agent 自己的请求都进不来。
它**没有** `async` 开关——这条命令不可能同步跑完。

判据是 `ResourceFormatImporter::get_importer_by_file()`（有没有导入器认这个文件），
不是 `get_file_import_is_valid()`：后者对 `TextFile`/`OtherFile` 也返回 true，会把
`.tscn`/`.log`/`.gd` 一起算进来（实测空工程收集到的是 `res://main.tscn` 与
`res://engine.log`）。

---

## 3. 采集源是怎么装上的

`_install_sources()`（`event_hub.cpp:223`）每帧被 `tick()` 调一次，做三件事：

1. 全部信号都有结论（OK 或 FAILED）→ **立刻返回**。这是每帧都走的主路径，
   只做 6 次枚举比较，不碰 `get_singleton()`。
2. 失败过就等 15 帧（≈250 ms）再试（`install_cooldown_`）。
   为什么不一帧一帧试：AgentHost 在 SCENE 级就构造了，那时 `EditorInterface` /
   `EditorFileSystem` 还不存在，每帧去问纯属浪费；而编辑器初始化是秒级的事。
3. 每个信号**单独一个状态**，不是每个事件一个。`scene.changed` 需要三条信号同时可用，
   混成一个状态会出现"第一条连上了就置 OK，后两条再也不去连"的半死状态。

三态语义（`event_hub.h:170-179`）：

| 状态 | 含义 | 后续 |
|---|---|---|
| `UNKNOWN` | 宿主单例还没就绪 | 下个周期重试 |
| `OK` | 连上了 | 不再重试 |
| `FAILED` | 信号不存在 / connect 失败 | **永久**不可用，不再重试 |

`FAILED` 与 `UNKNOWN` 必须分开：混在一起要么把"没就绪"永久判死，
要么把"拼错的名字"每帧重试。

---

## 4. 合并、丢弃、限流的确切数字

| 常量 | 值 | 位置 | 作用 |
|---|---|---|---|
| `kMaxQueuedEvents` | 512 | `event_hub.h:53` | 出站队列上限，超了丢**最旧**的 |
| `kMaxFlushPerTick` | 64 | `:59` | 每帧最多投递多少条，超了下帧继续 |
| `kMaxSelectionNodes` | 64 | `:64` | 一条选中事件最多带多少路径 |
| `kMaxFileEventsPerTick` | 8 | `:69` | 每帧最多几条文件变更 |
| `kStateSampleIntervalTicks` | 15 | `:75` | 状态采样周期（帧） |
| `kMaxMinIntervalMs` | 60000 | `:79` | 客户端能设的限流上限 |

**丢最旧而不是最新**（`_enqueue` :598-615）：事件的价值随时间衰减，最新的一条才描述"现在"。
"满"只会发生在 `tick()` 没被调用的病态情况（引擎暂停、每帧预算被别的东西吃光）。

**每帧投递上限**（`_flush` :617-670）：一次爆发几百条时，把主线程卡在 JSON 序列化上
会直接违反 `docs/08` 的每帧预算。唯一的例外是退出时刷完整个队列。

**同一帧只序列化一次**：同一条事件的线上字节对所有订阅者完全一样，
逐 peer 重新 stringify 是纯浪费（爆发时 × N 个 peer 就是 N 倍 CPU）。

**没人订阅就一条都不发**，而且是 O(1) 判断（靠 `subscriber_count_` 计数表），
不是遍历 peers。

---

## 5. 已知空白（这些是设计取舍，不是 bug）

| 空白 | 后果 | 为什么这么定 |
|---|---|---|
| 只改属性、不动结构 | **不产生 `scene.changed`** | 唯一的信号 `tree_changed` 没有节点参数，且被编辑器 UI 自身弄成每帧心跳；用了就信噪比归零 |
| 事件不含变更路径 | 要详情必须再读一次 | 删 5000 节点时路径数组比场景还大 |
| 不重放、无 `resume_from_seq` | 断线期间的事件永远拿不到 | 需要磁盘日志 + 游标存储 + 清理策略，而重连后第一件事本来就是全量读 |
| 无限流以外的背压 | 客户端慢 → 队列丢最旧 | 主线程不能被一个慢客户端拖住 |
| 只有编辑器构建有采集源 | 导出后的游戏里这些事件 `unavailable` | 没有编辑器就没有场景可采；`agent.subscribe` 的 `unavailable` 会说清楚 |
| agent 自己的写操作也产生事件 | 会收到自己造成的回声 | 它走的是真实撤销栈，和用户手工改没有区别 |

最后一条不是缺陷但客户端要处理：调完 `scene.node.create` 之后会收到 `scene.changed`。
工具回包里的 `snapshot_after` 已经是变更后的状态，事件只是额外的回声。

---

## 6. 出问题时看哪里

`agent.stats` 的 `events` 块就是 `EventHub::get_stats()` 的原样输出。

有一个细节必须先知道：**`agent.stats` 默认走 IO 线程快路径**，而 `EventHub` 的
`peers_` / `queue_` 都是主线程容器，从 IO 线程直接读就是数据竞争。所以这块统计
走的是文本镜像：主线程每 **30 帧**（60 fps 下约 0.5 s）序列化一次，快路径把这段
JSON 原文贴进响应。结论：

- 关掉 IO 线程（`--agent-no-io-thread`）→ 走主路径，数值**实时**。
- 默认（IO 线程开）→ `events` 块**最多滞后 30 帧**。刚订阅完立刻查，可能还看不到
  `by_event` 里那一项——再查一次就有。

两条路径给出的字段与形状完全一致（同一个 `get_stats()` 序列化出来的），
只有新鲜度不同。

字段：

| 字段 | 回答什么问题 |
|---|---|
| `installed` / `connections` / `install_attempts` | 采集源装上了吗？重试了几次？ |
| `sources` | 每个事件 `ok` / `pending` / `failed` |
| `available_events` / `unavailable_events` | 现在哪些事件真的能来 |
| `by_event` | 每个事件有几个 peer 在订阅 |
| `peers` / `subscriptions` | 连了几个客户端 |
| `queue_depth` / `max_queue` | 积压多少（一直是 512 = 有人在丢） |
| `emitted` / `sent` | 进队列多少条、真发出去多少条 |
| `dropped` | 队列溢出丢了几条 |
| `rate_limited` | 被 `min_interval_ms` 挡了几条 |
| `merged` | `scene.changed` 合并了多少次 |
| `state_samples` | 状态采样跑了多少轮 |
| `file_events_suppressed` | 文件事件被 8 条上限挡掉多少 |
| `scene_seq` | 当前 `scene.changed` 序号 |
| `engine_ready_sent` / `shutting_down_sent` | 那两条只发一次的发了吗 |
| `log_attempts` | 进过多少次 `emit_log`（含无人订阅早退） |

**最有用的一对是 `sent` 与 `emitted`**：`emitted` 涨而 `sent` 不涨，
说明"引擎一直在发，但没有订阅者或全被限流"——这一对能区分"采集端没工作"
与"订阅端配错了"。

还有一个陷阱：`log_attempts` 涨而 `sent` 不涨，多半是**没加 `engine.read` 能力位**，
或者忘了把 `log` 放进订阅列表。

---

## 7. 客户端纪律

1. **用 `seq` 检测丢失。** `scene.changed` 的 `seq` 跳号 = 中间有事件被限流或丢弃，
   该做一次 `scene.tree.get` 全量读，而不是假设"没收到就等于没变"。
2. **收到事件就重读，不要试图合并增量。** 事件是心跳，不是数据。
3. **重连后先全量拉状态。** 没有任何补发机制，也别去等 `engine.ready` 重发。
4. **检查 `unavailable`。** 非空就说明你等的东西不会来，早点换策略而不是死等。
5. **`min_interval_ms` 是双刃剑。** 设大了省流量但会漏事件（`seq` 跳号），
   在"要精确性"的场景里保持 0。
6. **`truncated` 必须看。** `editor.selection_changed` 的 `nodes` 只有前 64 条，
   `count` 才是真实数量。

---

## 相关

- [ADR-0005](../adr/0005-event-stream-coalescing.md) — 为什么是合并计数而不是变更流
- [05-protocol.md](05-protocol.md) — 完整的 JSON-RPC 协议
- [14-ux-operations.md](14-ux-operations.md) §4 — 事件在 UX 层的取舍
- [08-performance.md](08-performance.md) — 每帧预算
- [16-gotchas.md](16-gotchas.md) — 事件相关的踩坑记录
- `specs/protocol.toml:303-346` — 机器可读定义