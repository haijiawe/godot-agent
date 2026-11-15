<!--
dir
purpose: ObjectID ↔ 整数句柄、租约表、失效检测（不新建代际表）
owner: engine
layer: 2
depends: [metrics]
forbidden: [io, tools, editor]
-->
# engine/modules/agenthost/handle/ — 句柄与租约

## 为什么需要这一层

协议里 agent 拿到的不是指针，是一个整数（`specs/tools/scene.toml` 里类型为
`handle` 的参数）。裸指针跨帧使用必然踩空：agent 拿到句柄、用户手动删掉节点、
agent 再 `scene.node.set` —— 没有这一层就是 use-after-free。

引擎已经有 `ObjectID`（`core/object/object_id.h`）：它是 slot + validator 打包的
uint64，对象释放后 validator 变化，`Object::get_instance()` 直接返回 `nullptr`。
**所以本目录不新建代际表**，只做三件 `ObjectID` 不负责的事：

1. 把 64 位 ID 压成对 agent 友好的小整数（日志里可读、JSON 里省字节）；
2. 租约（lease）：记录"这个句柄是哪个连接要的"，连接断开时集中回收，
   否则一张大场景读两遍就把配额吃光；
3. 把"号没发过"和"发过但对象没了"区分开 —— 前者是 `not_found`，
   后者是 `stale_handle`，两者的 hint 完全不同（`protocol/errors.gen.h`）。

## 语义约定

| 情况 | `resolve()` 返回 | 调用方映射到 |
|---|---|---|
| 号是我们发的，对象还活着 | 对象指针，`status = OK` | 正常执行 |
| 号是我们发的，对象已释放 | `nullptr`，`status = STALE` | `stale_handle` |
| 号不是我们发的（乱填/上一进程的） | `nullptr`，`status = UNKNOWN` | `not_found` |

句柄号**永不复用**（单调递增），这样"旧句柄恰好命中新对象"这类幽灵 bug
在结构上就不存在。

## 租约计数规则

- `(peer_id, handle)` 是一等公民：同一个连接对同一个节点重复取句柄**不重复计数**。
  agent 反复 `scene.tree.get` 不会把自己挤爆。
- 租约总数上限来自 `specs/capabilities.toml` 的 `max_resource_leases`（4096）。
  超限时 `acquire()` 返回 `0`，调用方转成 `quota_exceeded`（带 `limit` / `actual`）。
- `release_peer()` 在连接断开时由 dispatch 调用；一个连接没了，它的租约一起走。

## 当前文件

| 文件 | 内容 |
|---|---|
| `handle_table.h` / `.cpp` | `agenthost::HandleTable`：`acquire` / `resolve` / `release_peer` / `lease_count` / `prune_dead` |

## 不做的事

- 不认识 Node / Resource / SceneTree：只认 `Object *`，任何对象都能发句柄。
- 不加锁：约定只在主线程调用（`dispatch/` 的队列保证这一点）。
- 不做持久化：句柄是进程内概念，重启即全部失效。