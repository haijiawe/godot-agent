# G65 统一引擎对象层

> 状态：**已完成并真机验收**。`engine.object` 从“只创建游离对象”扩展为统一对象入口：`attach` 接管编辑场景节点、`res://` 资源与 editor-only Engine 单例，`inspect` 读取类/属性/方法/信号，原有 `get/set/call/release/list` 对同一句柄生效。不新增产品工具，仍为 **62 个 / 12 个能力位**。真机 `tests/g65_unified_object.py` **69 项 0 失败**；同构建 G23 回归 **57 项 0 失败**。`engine.object` 仍是 T3、editor-only、`dry_run`；attached 对象的写/调用走动态确认门，并明确回报 `raw=true`、`undo_recorded=false`。

## 1. 问题与取舍

G23 的 `engine.object` 只能 `create` ClassDB 游离对象。原生 agent 能创建材质、`Animation`、`Node` 实例，却拿不到**编辑器里已经存在的**场景节点、已加载资源和编辑器单例；要操作它们只能绕回 `scene.*` / `resource.*` 的域工具，遇到域工具没覆盖的属性或方法就断了。

G65 不新增几十个域工具，也不复制 v1 的 `engine.create/set/call/get/release`，而是把“对象来源”和“对象操作”拆开：

| 层 | 入口 | 说明 |
|---|---|---|
| 接入 | `engine.object action=attach` | 把已有 Node / Resource / editor-only singleton 借入会话句柄表 |
| 认识 | `engine.object action=inspect` | 返回类、继承、instance_id、脚本、属性/方法/信号元数据 |
| 操作 | `get` / `set` / `call` | 复用 G23 的读写与调用，不再关心对象是创建还是接管 |
| 释放 | `release` | 只释放句柄租约，不删除借来的对象 |
| 枚举 | `list` | 返回 `attached/origin/label`，能区分游离对象与接入对象 |

这样可以覆盖“场景节点上的自定义脚本方法”“已加载 Animation 资源的属性”“EditorInterface 返回的对象”等此前没有入口的情况，同时保持工具面不膨胀。

明确**不做**：任意 shell、任意进程启动、进程内存读写、任意可执行文件加载、凭据读取、反作弊绕过；也不做任意 GDScript 表达式求值。需要脚本逻辑仍走 `script.run`，需要可撤销的场景/资源编辑仍走 `scene.mutate` / `resource.mutate` / `material.mutate`。

## 2. 契约

`engine.object` 的 action 从 6 个增至 8 个：

| action | 用途 |
|---|---|
| `create` | 按 ClassDB 类名创建游离对象（G23 原行为） |
| `attach` | 接管已有 Node / Resource / editor-only singleton |
| `inspect` | 读取对象元数据：类、继承、instance_id、脚本、属性、方法、信号 |
| `get` | 读属性；`handle_objects` 可把返回值中的 Object 自动变成句柄 |
| `set` | 批量校验后写属性；attached 对象需要动态确认 |
| `call` | 调用方法；attached 且非只读方法需要动态确认 |
| `release` | 释放句柄；借来的对象保留 |
| `list` | 列出本会话句柄及 `attached/origin/label` |

新增参数：

| 参数 | 类型 | 默认 | 说明 |
|---|---|---|---|
| `kind` | string | `auto` | `node` / `resource` / `singleton` / `auto`；`auto` 按 `res://` 路径、`name` 或节点路径推断 |
| `path` | string | `""` | `node` 的逻辑路径（如 `/root/Main/Child`）或 `resource` 的 `res://` 路径 |
| `name` | string | `""` | `singleton` 的 Engine 单例名（如 `EditorInterface`） |
| `handle_objects` | bool | `true` | `call` / `get` 是否把返回值中的 Object 自动接入为句柄 |

`attach` 的约束：

- **node**：只接受当前编辑场景根内的逻辑路径。`/root/Main`、`/root/Main/Child` 可用；`/root/Other` 回 `invalid_params` 并带 `edited_root`；根内不存在的路径回 `not_found`。
- **resource**：只接受 `res://` 且 `ResourceLoader::exists` 为真的路径；`user://` 回 `invalid_params`，不存在回 `not_found`。用 `CACHE_MODE_REUSE` 加载，和编辑器当前缓存保持同一实例。
- **singleton**：只接受 `Engine::is_singleton_editor_only()` 为真的单例。实测 `EditorInterface` 可接入；`OS` 回 `precondition_failed`，并带 `reason="only editor-only singletons are attachable"`。
- `dry_run` 会校验路径/类型并回 `would_attach`，但不创建句柄；`attach` 不写 `UndoRedo`。

`inspect` 返回：

| 字段 | 说明 |
|---|---|
| `handle` / `class` / `inherits` / `instance_id` | 基本身份 |
| `attached` / `origin` / `label` | 是否借入、来源（`detached` / `node` / `resource` / `singleton` / `return`）、展示路径 |
| `is_node` / `is_resource` / `is_refcounted` | 类型判断 |
| `script` | 有脚本时返回 `res://` 路径 |
| `properties[]` | `name/type/class_name/hint/hint_string/usage`，过滤内部/分组伪属性 |
| `methods[]` | `name/return_type/args/default_args/flags` |
| `signals[]` | `name/args` |
| `counts` / `truncated` | 各类计数与是否截断 |
| `missing[]` | `names` 过滤里没找到的名字 |

`names` 同时过滤属性/方法/信号，最多 256 项；`limit` 默认 100、范围 1..256。

## 3. 生命周期与实现

### 3.1 Store 的两种所有权

`engine/modules/agent/engine/engine_object_store.{h,cpp}` 的 `Entry` 新增：

- `attached`：是否借入；
- `origin`：`detached` / `node` / `resource` / `singleton` / `return`（返回值自动接入）；
- `label`：展示用路径或单例名。

`create` 仍是 `attached=false`、`origin="detached"`、`owned=true`。`attach`：

- 不拥有对象；`release` 只擦除句柄，不 `memdelete`，回包 `object_preserved=true`；
- `RefCounted`（含 `Resource`）用强 `Ref` 保活，避免 `ResourceLoader` 弱缓存导致悬空；
- Node / singleton 用 `ObjectID` 做 stale 校验，不持强引用，避免阻止场景释放；
- 同一会话对同一对象重复 `attach` 返回原句柄，并回 `existing=true`；
- 同一对象可被不同会话各自持有句柄；`_erase_entry` 只清自己那条 `by_object` 映射，`handle_for` 有线性回退，避免跨会话互相踩。

句柄上限仍是 256，单调递增不复用；释放后访问回 `stale_handle`，未知/跨会话回 `not_found`。

### 3.2 返回值自动句柄化

`engine_tools.cpp` 新增 `_safe_value_with_handles` / `_object_return_value`：

- `call` 默认 `handle_objects=true`，把返回的 Object、Array 中的 Object、Dictionary 中的 Object 递归转成 `{handle, class, instance_id, origin, attached, label}`；
- 单次调用最多自动创建 **64** 个句柄；超限时对象只回摘要并带 `handle_omitted=true`，数组/字典截断带 `__truncated__`；
- 标量仍走 G20 的 JSON 安全化，最大深度 8、单容器 256 项；
- `handle_objects` 默认 true（`call` 与 `get` 都生效）；返回对象只自动登记句柄，不额外写状态。

这让 `EditorInterface.get_edited_scene_root()` 直接返回已存在的场景根句柄，`get_selection()` 返回 `EditorSelection` 句柄，随后可以继续 `call`，不需要手工二次 `attach`。

### 3.3 动态确认门

G65 没有给 `engine.object` 加静态 `requires_confirmation`，而是按对象来源动态判定：

- `set`：attached 对象在非 `dry_run`、未确认时回 `confirmation_required`，带 `confirm_request`；确认后写入，回 `raw=true`、`undo_recorded=false`。
- `call`：attached 对象且方法不是只读时同样确认；只读判定是 `get_*`、`is_*`、`has_*`、`can_*`、`find_*`、`to_*`、`validate_*` 前缀加少量明确白名单（`get_class`、`get_instance_id`、`get_path`、`get_name`、`get_scene_file_path`、`is_inside_tree`、`is_node_ready`、`has_method`、`has_signal`）。
- `dry_run` 在确认判断之前返回：`set` 回 `old_values/new_values`，`call` 回 `arg_types`，都不写、不执行。
- 自动句柄化本身不写场景、不调用方法，只登记句柄。

只读判定是**保守的前缀启发式**：以 `get_` 开头但实际会改状态的自定义方法可能被误判为只读；不确定时调用方应把方法当作写操作，或用 `dry_run` 先检查。反过来，名字不以这些前缀开头的 getter（如 `ping`）会被要求确认，这是安全侧的误报，不是执行失败。

### 3.4 脚本方法调用

`call` 先按 `p_object->get_method_list()` 找 `MethodInfo`，因此能拿到 GDScript 方法的参数类型与默认参数；ClassDB 有 `MethodBind` 时优先用 `bind->get_argument_count()`，没有时用 `MethodInfo.arguments/default_arguments` 校验 arity。参数按 `PropertyInfo` 走 `_coerce_property`，与属性写入共用同一套类型收敛。

调用失败时回包带 `call_error`、`argument`、`arg_types`、`expected_types`；如果对象有脚本但 `script_instance == nullptr`，额外回 `script_instance=false` 与 `reason`，提示编辑器内需要 `@tool` 脚本。这是 G65 调试中实际踩到的根因：非 `@tool` 脚本在编辑器里只有脚本资源、没有实例，`has_method`/`get_method_list` 能看到方法，但 `Object::callp` 会回 `CALL_ERROR_INVALID_METHOD`。

## 4. 安全边界

`engine.object` 是 `editor.control` / T3 / editor-only / `dry_run=true`，只在危险档可见；游戏进程不出现。attach 只扩大“能指向哪些已有对象”，不扩大“能执行什么”：

- Node 必须在编辑场景根内，不能借 `/root` 下的编辑器内部节点；
- Resource 必须在 `res://`，不能用 `user://` 或绝对路径；
- singleton 只允许 editor-only，`OS`、`Engine`、`ProjectSettings`、`ResourceLoader` 等进程级单例不能借；
- `free`、`queue_free`、`call_deferred`、`set_deferred`、`add_child`、`add_sibling`、`remove_child`、`reparent`、`set_owner`、`set_scene_file_path`、`change_scene_to_file`、`change_scene_to_packed`、`quit` 仍被 `_method_is_blocked` 拒绝；
- `set` / `call` 对 attached 对象的真实修改不写 `UndoRedo`，也不改 `scene_version`；需要可撤销的修改仍走域工具；
- 没有 shell、进程、内存、可执行文件入口。

## 5. 真机验收

`tests/g65_unified_object.py` 使用 `tests/fixtures/g65-project`：

- `main.tscn`：`Main`（`main.gd`）/ `Child`（`Node2D`，position 10,20）/ `Other`；
- `main.gd`：`@tool`、`@export var counter:int=0`、`bump(amount:int)`、`get_counter()`；
- `probe.tres`：`Animation`，`length=2.5`。

覆盖组：

| 组 | 断言 |
|---|---|
| 工具面 | `engine.object` 在位，工具总数仍 62 |
| attach node | dry-run 不发票；真实 attach 回 `handle/origin=node/class=Node2D/label`；重复 attach 复用句柄且 `existing=true` |
| inspect | 能看到 `position` 属性、`set_position` 方法、`tree_entered` 信号；脚本对象回 `script=res://main.gd` |
| get/set | 读 `position`；raw set 先 `confirmation_required` 带 token，确认后写入并回 `raw=true`、`undo_recorded=false`；读回 `(25,35)` |
| call | `get_position` 免确认；`set_position` 需确认，确认后读回 `(50,60)`；只读/写方法都回 `attached` 元数据 |
| 自定义脚本 | `get_counter` 免确认；`bump(5)` 需确认，确认后返回 5、`counter` 读回 5 |
| resource | attach `probe.tres` 回 `Animation`；读 `length=2.5`；确认后改 3.5 并读回 |
| singleton | attach `EditorInterface`；`get_editor_scale` 返回数值；`get_edited_scene_root` 自动句柄等于已 attach 的 root 句柄；`get_selection` 返回 `EditorSelection` 句柄，继续 `get_selected_nodes` 返回数组 |
| 错误 | `OS` 非 editor-only、`user://` 资源、缺失资源、未知 kind、根外节点、根内缺失节点分别回 `precondition_failed`/`invalid_params`/`not_found` |
| release | 释放 attached 句柄回 `object_preserved=true`；重新 attach 成功；`list` 含 `attached/origin/label` |

结果：**69 passed / 0 failed**；构建 `%TEMP%\g65-build-6.log` EXIT=0，测试 `%TEMP%\g65-test-8.out`。G23 回归 **57 passed / 0 failed**（`%TEMP%\g65-g23-3.out`），说明 `create/get/set/call/release/list` 的游离对象语义未回归。同构建回归：G1 L2 32/0、G1 L3 83/0、G2 103/0、G3 187/0、G20 51/0、G64 43/0（日志 `%TEMP%\g65-reg6-*.out`）。

## 6. 边界

1. **编辑器内自定义脚本必须 `@tool`**：非 `@tool` 脚本在编辑器里没有 `script_instance`，方法能看到但调不动；游戏模式不受此限。工具会回 `script_instance=false` 与原因文本。
2. **非 `@export` 变量不出现在属性表**：GDScript 的非导出成员不在 `get_property_list()`，`get/set` 看不到；通过脚本 getter/setter 方法或 `script.run` 访问。
3. **raw 写/调用不进撤销栈**：attached 对象的 `set`/`call` 返回 `undo_recorded=false`，不改 `scene_version`；可撤销修改仍走 `scene.mutate` / `resource.mutate` / `material.mutate`。
4. **只读判定是启发式**：前缀命中的自定义方法可能被误判为只读，未命中的 getter 会多一次确认；安全优先。
5. **自动句柄有预算**：单次最多 64 个，超过只回摘要；不会无限扩张句柄表。句柄仍受 256 上限约束。
6. **一次一个对象**：`attach/set/call` 不做批量；多节点/多资源批量仍走域工具或多次调用。
7. **不覆盖游戏进程**：`engine.object` editor-only，游戏运行时对象、节点、脚本实例不在本工具范围内；游戏侧控制走 G4 的 `runtime.*` 与游戏命令桥。
8. **不提供 `free` 语义**：借来的节点/资源/单例只能 `release` 租约，不能通过本工具删除；删除场景节点仍走 `scene.mutate delete`（带确认门）。
