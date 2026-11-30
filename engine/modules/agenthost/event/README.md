<!--
dir
purpose: 事件流：场景变更/选择变更/帧事件的采集与推送
owner: engine
layer: 2
depends: [protocol, metrics]
forbidden: [tools]
-->
# engine/modules/agenthost/event/ — 事件推送

## 为什么需要事件（不是"协议里列了所以要实现"）

M1–M3 的交互是**纯请求-响应**：agent 问，引擎答。这在一种场景下会失效——
**用户在 agent 两次调用之间改了东西**。

真实例子（我们自己的 LLM 验收里出现过）：模型拿到 `scene.tree.get` 的结果，
思考了 3 秒，然后按当时的节点句柄去 `scene.node.set`。这 3 秒里用户手动删了
那个节点，于是模型收到 `stale_handle`，而它不知道该刷新什么——只能整棵树重读。

有事件之后，agent 可以在两次调用之间收到 `scene.changed`，知道"世界变了，该重读"，
而不是靠试错发现。**这是把 agent 从"盲目轮询"变成"响应式"的唯一手段。**

## 放什么

- 引擎侧采集：连接引擎信号（`Node::tree_exited`、`EditorSelection` 的
  `selection_changed`、`SceneTree::node_added/removed`），转成
  `specs/protocol.toml` 里 `[[event]]` 定义的形状。
- 过滤与合并：同一个帧里删了 50 个节点不该产生 50 条事件（见下面的纪律）。
- 投递：交给 dispatch 的 `RpcSink::send_text`，**由订阅关系决定发给谁**。

## 不放什么

- 不放工具逻辑（那是 `tools/`）。
- 不放 socket（那是 `io/`）。
- 不放撤销（那是 `undo/`）。

## 三条纪律（踩过才知道）

1. **事件必须可丢**。客户端卡住或没读，事件队列不能无限涨——超过上限就丢最旧的
   并置 `dropped` 计数。丢事件最多让 agent 多做一次全量读；不丢会 OOM。
2. **同一帧内合并**。`scene.changed` 是"变了"，不是"变了 N 次"。带上
   `change_count` 让人知道这一帧改了多少个节点。
3. **不进撤销栈、不产生回包**。事件是 JSON-RPC notification（没有 `id`），
   客户端不能对它回包；如果它的处理也改了场景，那是另一次调用。

## 与订阅的关系

`agent.subscribe` 决定收哪些事件（`specs/protocol.toml` 的 `[[method]] agent.subscribe`）。
没订阅就**一条都不发**——不是"默认全发"。理由：事件是持续流量，默认全发会让
只想知道"场景长什么样"的客户端被无关事件淹没，而那正是我们踩过的坑。

## 实现落点（M4，已落地）

```
event/event_hub.h/.cpp   EventHub：订阅表 + 每帧 tick（合并/限流/投递）+ get_stats()
event/engine_logger.{h,cpp}  AgentLogger：把 ::OS 的日志旁听成 log 事件（限速 20 条/秒）
event/task_queue.h/.cpp  TaskQueue：帧切片队列，推进时发 task.progress / task.finished
dispatch/dispatcher_events.cpp   agent.subscribe / agent.unsubscribe 的参数校验与回包
runtime/agent_runtime.cpp        AgentHost 持有 EventHub，process_frame 里调 tick()
```

`EventHub : public Object`（**不**进 ClassDB，用 `memnew`/`memdelete`）——之所以不是
纯 C++ 类，是因为信号连接的目标必须是 `Object`（`Object::connect` 收 `Callable`，
`callable_mp` 要一个 `Object*` 才能绑成员）。

**信号是惰性安装的**：`AgentHost` 在 SCENE 级初始化时构造，那时编辑器单例
（`EditorInterface` / `EditorFileSystem` / `EditorSelection`）还不存在。所以第一次
`tick()` 才尝试连接，连不上就退避 15 帧再试；**先 `has_signal()` 再 `connect()`**——
`Object::connect` 对不存在的信号会 `ERR_FAIL`，不先查会让每次重试都刷一行错误。

### 哪些事件真的有采集源

| 事件 | 上游信号 | 位置 |
| --- | --- | --- |
| `scene.changed` | `SceneTree::node_added` / `node_removed` / `node_renamed` | `scene/main/scene_tree.cpp:2010-2012`（发射点 `:157`/`:165`/`:172`） |
| `editor.selection_changed` | `EditorSelection::selection_changed` | 注册 `editor/editor_data.cpp:1339`，发射 `:1398` |
| `editor.state_changed` | `SceneTree::scene_changed` + 15 帧采样 | `scene/main/scene_tree.cpp:2008`（发射 `:1711`） |
| `scene.file_changed` | `EditorFileSystem::resources_reload` | `editor/file_system/editor_file_system.cpp:3724` |
| `engine.ready` | 无信号，由 `AgentHost` 调 `EventHub::notify_engine_ready()` | `event/event_hub.cpp`（进程内只发一次；无订阅者时不消耗这次机会） |
| `engine.shutting_down` | 无信号，由 `AgentHost` 调 `EventHub::notify_shutting_down()` | `event/event_hub.cpp`（**同步刷完队列**：tick 不会再来） |
| `log` | `::OS::add_logger()` 挂上去的旁听器 | `event/engine_logger.{h,cpp}`（`AgentLogger : public Logger`） |
| `task.progress` | `TaskQueue::tick()` 每推进一片发一条 | `event/task_queue.cpp`（提交时先发一条 `done=0`） |
| `task.finished` | 同上，任务结束/失败时发（成功失败都发，靠 `ok` 区分） | `event/task_queue.cpp` |

`scene.changed` 只用 `node_*` 三条、**不用** `tree_changed`（`scene_tree.cpp:2007`）：
它没有 node 参数且编辑器 UI 也会触发，按帧合并后会退化成"每帧一条心跳"，等于把
这条事件废掉。代价是纯属性/资源改动（不增删节点）不产生 `scene.changed`——那种改动
本来也不在 spec 的 `added/removed/changed` 语义里。

节点事件必须**过滤到 `edited_scene_root()` 子树内**（`scene/main/scene_tree.h:428`），
否则编辑器自己加的内部节点（inspector、dock 里的临时节点）会全部混进来。
子树判断走 `get_parent()` 链而**不用** `Node::is_ancestor_of`（`node.h:566`）：后者
用 `data.depth` 走捷径，节点刚出树时不可靠；而 `node_removed` 的发射点
（`node.cpp:433`）在 `_propagate_exit_tree` 清父链之前，所以父链遍历在那时依然有效。

### 哪些事件没有采集源（不是忘了，是没有可靠信号）

**现在没有。** `specs/protocol.toml` 登记的 9 条事件全部有源，`agent.subscribe` 的
`unavailable` 正常为空数组。最后补上的两条是 `task.progress` / `task.finished`：
它们曾经挂在"没有异步任务队列，所有工具同步执行"上，2026-11-17 加了
`event/TaskQueue`（帧切片队列）之后理由不成立了，所以 `_source_state()` 改成 `OK`
——继续报 FAILED 就是谎报。

帧切片队列为什么不是工作线程：模块要碰的东西（`Node*`、`EditorFileSystem`、撤销栈）
只有主线程安全，所以"异步"在这里的意思是**不阻塞单次调用返回**，活切片每帧推进，
上限 8 个任务、每帧 2 ms 预算。首个生产者是 `resource.reimport` 的 `async=true`。

下面这段描述"订阅了但没有源"的行为仍然成立——它是 `agent.subscribe` 的协议语义，
只是当前没有任何事件会走到这一档。

订阅了它们**不会报错**：`agent.subscribe` 照常返回成功，但把它们列进回包的
`unavailable` 数组，`EventHub::get_stats().unavailable_events` 里也能看到。

> 历史备注：`engine.ready` / `engine.shutting_down` / `log` 此前也在这张表里，
> 理由分别是"编辑器没有唯一就绪时刻"、"`WSServer::stop()` 不等关闭帧发完"、
> "引擎 `print_line` 是自由函数不经过信号"。前两条改由本模块自己产生
> （`notify_*`，生命周期由 `AgentHost` 掌握，不再依赖编辑器时序）；第三条
> 找到了正确入口——`::OS::add_logger()`（`core/os/os.h:395`），
> 引擎所有 `print_line` / `ERR_FAIL` 最终都会经过 CompositeLogger 链，
> 旁听即可。**注意 4.8 没有 `::OS::remove_logger`**，所有权移交的细节见
> `event/engine_logger.h` 文件头。

### 统计口径（`get_stats()`）

`available_events` / `unavailable_events`（按时钟真实可投递性划分）、`by_event`
（每个事件当前的**订阅者个数**，用来回答"这条通知发出去会到谁手上"）、`sources`
（按信号源分组的状态 `ok`/`failed`/`pending`——只看 `available_events` 分不出
"编辑器还没初始化完"和"这个构建根本没有"）、`installed`/`connections`/
`install_attempts`（信号装了几条、试了几次）、`queue_depth`/`max_queue`（512）/
`max_flush_per_tick`（64）、`emitted`/`sent`/`dropped`（队列满丢最旧）/
`rate_limited`（被 peer 的 `min_interval_ms` 挡下的投递次数）/`merged`（被合进同一条
`scene.changed` 的节点事件数）/`state_samples`/`file_events_suppressed`（单帧文件
事件超 8 条被丢的）/`scene_seq`/`min_interval_cap_ms`（60000）/
`engine_ready_sent`（"只发一次"用掉没有）/`shutting_down_sent`/
`log_attempts`（进过 `emit_log` 的次数，含无人订阅早退的）。

"丢"都必须记账：`emitted` 与 `sent` 之差要能被 `dropped` + `rate_limited` + `merged`
+ `file_events_suppressed` 解释，否则说明有地方在静默扔事件。