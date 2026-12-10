# G23 持久引擎对象句柄

> 后续变化：G65 已把 `engine.object` 扩展为统一对象层（`attach/inspect` + 场景节点/资源/editor-only 单例），当前工具仍为 62 个；本文保留 G23 收口时的“只创建游离对象”口径与 57 项证据，最新行为见 [69-g65-unified-object-layer.md](69-g65-unified-object-layer.md)。
>
> 状态：**已完成并真机验收**。新增 `engine.object` 一个产品工具；产品工具从 48 增至 **49 个 / 12 个能力位**。真机 `tests/g23_engine_object.py` **57 项 0 失败**；同构建 G1/G2/G3/C6/G11/G14/G15/G16/G17/G18/G19/G20/G21/G22 回归全绿。句柄只指向工具创建的**游离对象**，不进场景、不进 `UndoRedo`、不跨会话。

## 1. 范围与取舍

v1 的引擎反射有 `engine.classdb.create/call/set` 三个持久句柄工具，加上 `describe`、`quit`、settings 等共 9 个。v2 在 G20 只做了 `engine.classdb` 与一次性 `engine.call`，明确不引入持久句柄；代价是“创建一个材质/网格/Animation，先设属性再调多个方法”必须每次重新实例化，无法跨调用保持状态。

G23 不逐个恢复 v1 的 create/call/set，而是新增一个高层入口 `engine.object`：

| action | 用途 |
|---|---|
| `create` | 按 ClassDB 类名实例化一个游离对象，可选属性包，返回句柄 |
| `get` | 读句柄对象的属性；可指定 `names`，不指定则读全部非内部属性 |
| `set` | 批量校验后一次写入多个属性；失败不产生半改状态 |
| `call` | 在句柄对象上调用一个已存在的方法，支持多个参数与返回值 |
| `release` | 释放句柄；普通 `Object` 直接销毁，`RefCounted` 释放强引用 |
| `list` | 列出本会话仍存活的句柄 |

保留 `engine.call`：它是“实例化 → 可选设属性 → 调一个方法 → 立即释放”的一次性快捷路径，适合只读探测；需要跨调用保持状态时才用 `engine.object`。两者共享 `editor.control` / T3，不新增能力位。

## 2. 契约

| 参数 | 类型 | 必填 | 默认 | 说明 |
|---|---|---|---|---|
| `action` | string | 否 | `"call"` | `create` / `get` / `set` / `call` / `release` / `list` |
| `handle` | int | 视 action | — | `get/set/call/release` 必填，必须 > 0 |
| `class` | string | `create` 必填 | `""` | ClassDB 类名；必须是可实例化的具体类 |
| `properties` | object | 否 | — | `create` / `set` 的属性包，`{属性名: 值}` |
| `names` | array | 否 | — | `get` 要读取的属性名数组；空数组表示全部 |
| `method` | string | `call` 必填 | `""` | 已存在的方法名 |
| `args` | array | 否 | — | `call` 的位置参数 |
| `limit` | int | 否 | `100` | `list` 最多返回多少条，1..256 |

返回字段按 action 不同：

| action | 关键字段 |
|---|---|
| `create` | `handle`、`class`、`inherits`、`is_resource`、`is_refcounted`、`properties_applied` |
| `get` | `handle`、`class`、`properties`、`count`、`truncated` |
| `set` | `handle`、`class`、`changed`、`old_values`、`new_values` |
| `call` | `handle`、`class`、`method`、`argc`、`return_type`、`result` |
| `release` | `handle`、`class`、`released` |
| `list` | `handles`、`count`、`limit`、`truncated` |
| 所有 dry-run | 对应的 `would_create` / `would_set` / `would_call` / `would_release` + `dry_run=true` |

对象属性值有两种句柄写法，刻意不混用：

- `{"object": N}`：`engine.object` 的引擎对象句柄；
- `{"handle": N}` 或裸整数：`resource.*` 的资源句柄（沿用 `resource_value::coerce`）。

## 3. 句柄生命周期

`engine/modules/agent/engine/engine_object_store.{h,cpp}`：

1. `create` 只接受 `ClassDB::class_exists` 且 `can_instantiate` 的类；抽象类、引擎内部类回 `precondition_failed`。
2. 每个条目记录 `handle`、`Object *`、`ObjectID`、`class_name`、`session`。普通 `Object` 由 store `memdelete`；`RefCounted` 由 `Ref<RefCounted>` 保活，`ClassDB::instantiate` 留下的初始引用被 `Ref(T*)` 消费。
3. 句柄单调递增、永不复用；释放后进入 `dead_handles`，再访问回 `stale_handle`，从未发过或属于别的会话回 `not_found`。
4. 上限 256；满时回 `too_large`，带 `limit` 与 `leases`。`list` 的 `limit` 上限也是 256。
5. 会话关闭时 `AgentHost::_destroy_session` 调 `release_session`，宿主清理时 `clear()` 与 resource/scene store 一起先于引擎对象库销毁。这是 `--quit-after` 干净退出的必要条件，不能把释放留到静态析构。

与 `scene.*` / `resource.*` 的边界：

- `engine.object` 创建的对象**不在编辑场景里**，也不在 `ResourceStore` 里；不能通过它拿到场景节点或已加载资源的句柄。
- 它不写 `UndoRedo`，也不改 `scene_version`；需要可撤销的场景/资源修改仍走 `scene.mutate` / `resource.mutate` / `material.mutate`。
- 对象是游离的，即使调用 `add_child` 也只影响游离子树，不会挂到 edited scene；但 `add_child`、`remove_child`、`reparent`、`free`、`queue_free` 等生命周期方法被直接拒绝，避免把游离对象变成第二套场景树。

## 4. 安全边界

`engine.object` 是 T3、`editor.control`、editor-only、`dry_run=true`，与 `engine.call` 同级。它不是“任意代码执行”工具，但仍能执行 ClassDB 方法，副作用由方法本身决定；调用方必须把它当危险档原语。

实现里挡掉两类东西：

- **进程级/单例类**：`SceneTree`、`MainLoop`、`Engine`、`OS`、`ProjectSettings`、`ResourceLoader`、`ResourceSaver`、`ClassDB`、`EditorInterface`、`DisplayServer`、`RenderingServer`、`AudioServer`、物理/导航 server、`WorkerThreadPool`、`Thread`、`Mutex`、`Semaphore`、`FileAccess`、`DirAccess`。这些类即使能实例化，也可能影响整个进程，不能由对象句柄工具创建。
- **生命周期/场景树方法**：`free`、`queue_free`、`call_deferred`、`set_deferred`、`add_child`、`add_sibling`、`remove_child`、`reparent`、`set_owner`、`set_scene_file_path`、`change_scene_to_file`、`change_scene_to_packed`、`quit`。

`set` 先对整批属性做“存在性 + 类型 + 对象类型”校验，全部通过后才写；任一失败回 `invalid_params` 并带 `property` / `expected` / `got`，不改任何属性。`call` 先检查方法存在、参数个数（非 vararg）和逐参数类型；`dry_run` 只校验并回 `arg_types`，不执行方法。

## 5. 真机验收

`tests/g23_engine_object.py` 复用 `tests/fixtures/g20-project` 的最小工程，只通过产品工具操作：

| 组 | 断言 |
|---|---|
| 工具面 | `engine.object`、`engine.call` 均可见；49 个工具 |
| create | `Node` 带 `name` 属性包创建成功，`handle>0`、`is_resource=false`、`is_refcounted=false`、`properties_applied=["name"]` |
| dry-run | `create` 回 `would_create`、`properties`，不分配句柄、`list` 仍为空 |
| list/get | 句柄在 `list` 中；`get names=["name"]` 回 `"G23Node"`；全量 `get` 至少有一个属性且包含 `name` |
| set | 改 `name` 回 `changed`、`old_values`、`new_values`，读回 `"G23Renamed"` |
| call | `get_name` 返回 `"G23Renamed"`、`return_type="StringName"`；`has_method` 参数传递正确；`set_name` dry-run 不改变名字 |
| RefCounted | `Animation` 带 `length=2.5` 创建成功，`is_resource=true`、`is_refcounted=true`；`set length=3.5`；`set_length(1.25)` 后 `get_length()` 回 1.25 |
| 错误 | 未知属性、错误类型、未知 `get` 属性、错误参数个数、`free`、`SceneTree`、缺 `handle`、未知 action、`limit=0` 分别回 `invalid_params` / `precondition_failed` |
| release | dry-run 不释放；live 释放后 `get` 回 `stale_handle` + `status="stale"`，`list` 不再包含该句柄 |
| 兼容 | `engine.call` 的一次性 `Node.get_class` 仍返回 `"Node"` |

结果：**57 passed / 0 failed**，日志 `%TEMP%\g23c-g23.out`，构建 `%TEMP%\g23-build-6.log`。

同构建回归：

| 测试 | 结果 | 关键口径 / 日志 |
|---|---|---|
| G1 | 83 PASS / 0 | 默认 51 / 只读 22 / 写档 39 / 危险 51，`%TEMP%\g23c-g1.out` |
| G2 | 103 PASS / 0 | `product_tool_count=49`，`%TEMP%\g23c-g2.out` |
| G3 | 187 PASS / 0 | 写档 38 / 只读 22 / 危险（max T2）38，`%TEMP%\g23c-g3.out` |
| C6 | 3/3 | 游戏进程只读 12 / 写档 17 / 危险 24，`engine.object` editor-only 不出现，`%TEMP%\g23c-c6.out` |
| G11 | 44 PASS / 0 | `%TEMP%\g23c-g11_workflow.out` |
| G14 | 66 PASS / 0 | `%TEMP%\g23c-g14_animation.out` |
| G15 | 113 PASS / 0 | `%TEMP%\g23c-g15_tilemap.out` |
| G16 | 106 PASS / 0 | `%TEMP%\g23c-g16_audio.out` |
| G17 | 112 PASS / 0 | `%TEMP%\g23c-g17_material.out` |
| G18 | 31 PASS / 0 | `%TEMP%\g23c-g18_logs.out` |
| G19 | 38 PASS / 0 | `%TEMP%\g23c-g19_script.out` |
| G20 | 51 PASS / 0 | 新增 `engine.object` 可见性与 49 工具断言，`%TEMP%\g23c-g20.out` |
| G21 | 56 PASS / 0 | `%TEMP%\g23c-g21.out` |
| G22 | 33 PASS / 0 | `%TEMP%\g23c-g22.out` |

无引擎校验：`python tools/check.py` → `tool-contracts: OK (49 tools, 12 capabilities)`、`python syntax: OK (30 files)`、`checks: OK`。

## 6. 边界

- **不是场景对象（G23 当时）**：G23 不能接管已打开场景的节点；G65 已补 `attach kind=node`，但仍是会话句柄 + 动态确认，不是 `scene.*` 的可撤销编辑。
- **不是资源仓库**：创建出来的 `Resource` 不在 `ResourceStore`，不能直接 `resource.save`；需要保存材质走 `material.mutate`，需要资源生命周期走 `resource.*`。
- **不跨会话**：句柄只属于创建它的会话；会话关闭即释放。没有“全局句柄表”。
- **不是任意代码执行**：只允许 ClassDB 可实例化类的已存在方法；没有脚本编译、没有表达式求值、没有 `free/queue_free` 和场景树生命周期方法。
- **仍未覆盖**：`engine.settings.get/set` 等进程级设置工具仍缺；G23 只补对象 create/get/set/call/release/list。`engine.quit` 已由 G34 补上（见 `docs/38`）。
- **打包冻结**：按用户要求不生成 G23 里程碑包；全部剩余域完成并统一验收后再打最终包。
