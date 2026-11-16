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