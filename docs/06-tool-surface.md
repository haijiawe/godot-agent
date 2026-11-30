# 06 · 工具面

工具面决定这东西好不好用。设计原则一句话：

> **少数高质量的高层工具覆盖 95% 的活，一个反射桥覆盖剩下的 5%，一个脚本口兜底。**

## 1. 三档抽象

| 档 | 名称 | 数量目标 | 例子 | 能力位 | 何时用 |
|---|---|---|---|---|---|
| **T1** | 策展工具 | ≤ 90 个 | `scene.node.create` | 各自声明 | 日常 95% |
| **T2** | 反射桥 | 2 个写入口（`engine.classdb.call` / `set`，已实现，仅 full 档） | `engine.classdb.call` | `engine.reflect.call` / `.write` | T1 没覆盖时 |
| **T3** | 脚本执行 | 2 个 | `engine.script.eval` | `engine.script` | 前两档都做不到 |

**现状**：`specs/tools/*.toml` 已登记 **114 个**工具（T1 44 / T2 57 / T3 13，共 310 个参数），**全部已实现**；
反射执行（`engine.classdb.call` / `set`）只在 full 档（`--agent-allow-all`）可见，
其余危险工具在 `--agent-allow-danger` 可见。

为什么不做"每个 ClassDB 方法一个工具"？9,838 个工具：
- `tools.list` 一次性传不完（几 MB schema）
- LLM 选不准（上下文里塞 9,838 个名字 = 全是噪声）
- 版本一变全失效

**T1 负责"好用"，T2 负责"完整"。** 这个分工是整个设计的核心取舍。

## 2. 命名规则

```
<域>.<对象>.<动作>
```

| 规则 | 对 | 错 |
|---|---|---|
| 全小写 + 下划线分词 | `scene.node.create` | `Scene.Node.Create` |
| 动词用祈使原形 | `create` `set` `get` `delete` `move` `connect` | `creates` `created` `setting` |
| 域内对象单数 | `node` `resource` `signal` | `nodes` `resources` |
| 不用缩写 | `property` `description` | `prop` `desc` |
| 不重复域 | `scene.node.create` | `scene.scene_node.create` |
| 查询用 `get`，变更用 `set`/`create`/`delete` | `node.get` / `node.set` | `node.info` |

**参数名全局统一**（这是 agent 少犯错的关键）：

| 参数 | 含义 | 类型 |
|---|---|---|
| `handle` | 单对象句柄 | int64（ObjectID 或 lease） |
| `path` | 场景内路径或 `res://` 路径 | string |
| `name` | 节点/资源名 | string |
| `type` | ClassDB 类名 | string |
| `parent` | 父节点句柄 | int64 |
| `properties` | 属性字典 | object |
| `depth` | 树展开深度 | int（默认 2，上限 8） |
| `limit` | 返回条数上限 | int（工具各自有默认值与上限） |
| `filter` | 过滤条件（类名/名字/路径子串） | object 或 string |
| `dry_run` | 只演练不落盘 | bool |
| `timeout_ms` | 单次调用超时 | int（上限 30000） |
| `confirm` | 二次确认令牌 `confirm_token` | string |

这 12 个词是**全库唯一的一套**，与 `specs/tools/README.md` 的"统一参数"表逐字对齐。
工具各自的额外参数必须挂在 `args` 里或用上面某个词的更严格子集表达——
**不要为单个工具发明第 13 个全局参数名**。

**`logs` / `script` 两个新工具族的参数名裁决**（2026-11-20）：上表是**全局**名字，工具专属参数不进表。

| 参数 | 谁用 | 裁决 |
|---|---|---|
| `path` | `script.test_run` | **复用**上表的 `path`（`res://` 下的 `.gd` 文件），语义与资源路径一致，不另起名字 |
| `timeout_ms` | `script.test_run` | **同名不同义，不互借**：上表那个是 `tools.call` 的**信封**参数（1..30000、事后判定）；工具自带的这个是**脚本执行预算**（默认 5000、1..60000、只在开始前校验）。客户端按层区分 |
| `source` / `lines` / `level` | `logs.read` | 工具专属，只出现在这一个工具的 `args` 里。**不要**提升成全局名（`source` 目前只有 `editor` / `agent` 两个值，泛化没有第二个用例撑着） |

## 3. T1 工具目录（v1 目标）

### 3.1 引擎元信息

| 工具 | 说明 | 能力 | undo |
|---|---|---|---|
| `agent.stats` | 帧时/FPS/内存/对象数/工具直方图（也当作保活请求） | — | — |
| `engine.info` | 版本/构建/平台/headless | — | — |
| `engine.settings.get` / `set` | ProjectSettings | `engine.settings.write` | 否 |
| `engine.quit` | 退出（带确认） | `engine.control` | — |

协议里**没有 `agent.ping`**（`specs/protocol.toml` 的 10 个方法里没有它）：保活用 `agent.stats`，
少一个方法就少一处状态要维护。

### 3.2 工具发现

| 工具 | 说明 |
|---|---|
| `tools.list` | 列工具（`names` / `params`（默认）/ `schema`，三档见 05 §4） |
| `tools.schema` | 单个工具的完整 schema（旧称 `tools.describe`，已统一为 `schema`） |
| `tools.call` | 统一入口，等价于直接调方法名 |

### 3.3 场景与节点（核心中的核心）

| 工具 | 说明 | 能力 | undo |
|---|---|---|---|
| `scene.tree.get` | 取子树（`depth`、`filter`） | `scene.read` | — |
| `scene.node.find` | 按 path/名字/类型查 | `scene.read` | — |
| `scene.node.get` | 读单个节点的属性集 | `scene.read` | — |
| `scene.node.create` | 创建节点（可带初始属性） | `scene.write` | ✅ |
| `scene.node.delete` | 删除（可带子节点策略） | `scene.write` | ✅ |
| `scene.node.set` | 批量设属性 | `scene.write` | ✅ |
| `scene.node.call` | **不单独提供**：通用方法调用只在 full 档走 `engine.classdb.call`（任意方法都是逃生口，不能下放到日常档） | `engine.reflect.call` | 否 |
| `scene.node.reparent` | 换父 + 保持变换 | `scene.write` | ✅ |
| `scene.node.rename` | 改名（非法字符拒绝并给 sanitized 建议） | `scene.write` | ✅ |
| `scene.node.duplicate` | 复制整棵子树（保留信号/组/脚本/嵌套场景实例） | `scene.write` | ✅ |
| `scene.node.group.add` / `remove` | 节点组（remove 的 undo 按原 persistent 恢复） | `scene.write` | ✅ |
| `scene.signal.connect` / `disconnect` | 连/断信号（disconnect 的 undo 按原 flags 重连） | `scene.write` | ✅ |
| `scene.signal.emit` | 触发信号（真执行要确认；无监听者仍算成功，`emitted=false`） | `editor.scene` | 否 |
| `editor.scene.open` / `scene.save` / `scene.new` | 打开/保存/新建场景；`scene.open` 不另设别名 | `editor.scene` | 否 |
| `scene.instantiate` | 实例化 `PackedScene`（保留嵌套场景实例） | `scene.write` | ✅ |

本表是 v1 目标；`specs/tools/scene.toml` 当前登记了 28 个场景工具
（`scene.tree.get`、`scene.node.get`/`find`/`create`/`delete`/`set`/`reparent`/`rename`/`duplicate`、
`node.group.add`/`remove`、`scene.signal.connect`/`disconnect`/`emit`、`scene.instantiate`、
`scene.save`/`new`，以及 `editor.undo`/`redo`/`selection.get`/`scene.open`、`engine.classdb.*` 等
按命名空间归到其它文件的工具）。`node.call` 刻意不单独做：它与 full 档
`engine.classdb.call` 是同一个能力，重复一个日常档入口等于绕过 `docs/07` 的反射分级；
`scene.open` 也不另设别名，唯一入口是 `editor.scene.open`。

### 3.3.1 节点引用与路径契约

一个节点有两种引用方式，两者都不能省：

- **`handle`（整数）**——唯一可靠的引用。它是 `HandleTable` 发的租约，内部包着 `ObjectID`，
  对已释放的节点会返回 `stale_handle` 而不是访问野指针（见 07 §5）。
- **`path`（字符串）**——给人看的、给日志和 dry-run 计划看的。**不能**当作唯一键：
  同名节点、重命名、跨场景时路径会变。

**句柄有两种失败，`specs/tools/scene.toml` 全局约定第 4 条把它们分开**（不要混为一谈）：

| 错误码 | 含义 | agent 该做什么 |
|---|---|---|
| `-32007 not_found` | 这个句柄**从来没发过**给本会话（或属于别的会话）：传了一个自己编的数，或从别处抄来的数 | 回头看 `tools.list` / 重新取——"你在编句柄" |
| `-32006 stale_handle` | 句柄**发过**，但它指向的对象已经不在树上了（被删、被用户删、场景重载） | 重新读取场景——"世界变了" |

两者的自纠动作完全不同，合成一个码 agent 只会做后者，于是对着自己编的句柄反复重读场景
直到轮次耗尽。另外 **`stale_handle` 不是永久状态**：`scene.node.delete` 只把节点从树上摘下来，
对象被撤销栈的 undo reference 保活；撤销把节点挂回树上后，**同一个句柄号会自动恢复可用**。

**`path` 的形状是契约**：必须是**从当前编辑场景根算起**的逻辑路径。

| 节点 | `path` |
|---|---|
| 当前编辑场景的根 | `/root/Main` |
| 根的直属子节点 `Box` | `/root/Main/Box` |
| 三级深节点 | `/root/Main/Group/ChildA/Deep` |

**不是**引擎真实节点路径。编辑器里当前编辑场景的根挂在一个 `SubViewport` 下面，它的
`Node::get_path()` 长这样：

```
/root/@EditorNode@20502/@Panel@14/.../@SubViewport@9892/Main/Box
```

里面的 `@EditorNode@20502` 是实例号，**每次启动都不同**。把这种路径回给 agent 有三个后果：
①它没法把路径写进自己的笔记或跨轮次复用；②日志与截图对不上；③任何按路径断言的地方
（测试、用户脚本）都无法稳定。所以路径必须按上表重建。

重建规则（实现见 `tools/builtin/scene_internal.h` 的 `scene_path()`）：

1. 从节点向上找，收集**所有**"父节点是 `SubViewport`"的那一层，取**离根最近**（最高）的那个当场景根。
   为什么取最高而不是取遇到的第一个：场景内部完全可以自己放 `SubViewport`（小地图、3D 预览、
   录制画面），取第一个会把根判到那个子视口上，路径就变成 `/root/Main/MiniMap/...` 这种错的；
2. 拼成 `/root/<场景根名>` + 从场景根到该节点的相对路径；
3. 节点不在当前编辑场景内（例如自动加载单例、编辑器自己的控件）→ 返回引擎真实路径，
   并在该条记录上额外出一个 `"path_is_logical": false`；这类节点只能用 `handle` 操作。
   该字段**只在为 false 时出现**（为 true 时省略），免得每条记录都多一个恒真的键。

`scene.tree.get` 的 `root` 参数、`scene.node.find` 的 `under`、以及各工具的 `parent` /
`new_parent` / `target` 只接受 **`handle`**，不接受路径字符串——路径会漂移，句柄不会。
（`scene.node.find` 另有 `path` 参数，那是"按路径查一个节点"，不是"用路径指定父节点"。）

### 3.3.2 属性值编码（JSON → Variant）

JSON 里没有 `Vector3`。如果要求调用方把值写成引擎类型，等于让 agent 无法设置位置——
而 `position` 是最常改的属性。所以**工具负责把 JSON 能表达的形状转成引擎类型**，
这张表是契约（`create` 的 `properties` 与 `set` 的 `properties` 共用）：

| 目标类型 | 接受的 JSON | 例子 |
|---|---|---|
| `float` | 数字（整数也接受） | `1` → `1.0` |
| `int` | 整数（整数值的浮点也接受，见 05 §10.1） | `3` |
| `bool` | `true`/`false` | |
| `String` | 字符串 | |
| `Vector2` | `[x, y]` 或 `{"x":…,"y":…}` | `[0, 2]` |
| `Vector2i` | 同上（取整） | |
| `Vector3` | `[x, y, z]` 或 `{"x":…,"y":…,"z":…}` | `[0, 2, 0]` |
| `Vector3i` | 同上（取整） | |
| `Vector4` | `[x, y, z, w]` 或同名对象 | |
| `Color` | `[r,g,b]`、`[r,g,b,a]`、同名对象、`"#rrggbb"`、`"#rrggbbaa"` | `[1,0,0]`、`"#ff000080"` |
| `Rect2` | `[x, y, w, h]` | |
| `Rect2i` | 同上（取整） | |
| `NodePath` | 字符串 | `"../Cam"` |
| `StringName` | 字符串 | |

表外的一律**不做隐式转换**：回 `invalid_params`，带 `data.expected`（引擎类型名）、
`data.got`（收到的类型名）、`data.property`（是哪个属性）。刻意不支持 `Transform3D` /
`Quaternion` / `Basis` / `PackedByteArray`——它们的 JSON 表示要么不唯一要么极易写错，
需要时用 `handle` + 引擎侧脚本，比让 agent 手算矩阵安全。

反方向（读）**与写方向对称**（`specs/tools/scene.toml` 全局约定第 5 条）：`scene.node.get`
回的是 Godot `Variant` 按这张表序列化后的形状——`Vector2/2i → {x,y}`、`Vector3/3i → {x,y,z}`、
`Vector4 → {x,y,z,w}`、`Color → "#rrggbbaa"`、`Rect2/2i → {x,y,w,h}`，其余类型原样。
与上表的对象形式一致，所以"读一个值、改一个分量、写回去"能闭合成环。

**明确禁止**把 `Vector3` 序列化成 `"(0, 2, 0)"` 这种字符串。那样 agent 既不能直接改一个分量，
也不能把读到的值原样写回去——读-改-写闭环从中间断掉，而它自己看不出是哪一半出的问题。
（早期实现确实这么干过，真模型场景"把 Box 移到 (2.5,1,0)"因此失败。）

### 3.3.3 `dry_run` 计划的形状

`tools.call` 的 `dry_run: true`（注意它在 `tools.call` 这一层，不在工具自己的 `args` 里）
对所有 `dry_run = true` 的工具生效，回的是**同一份响应信封**，`result` 里是计划：

```json
{ "ok": true, "dry_run": true, "ms": 0, "undo_seq": null,
  "result": {
    "action_name": "[agent] 新建 Node3D",
    "dry_run": true,
    "step_count": 5,
    "steps": [
      { "op": "keep_alive", "side": "do", "target": "Node3D#9123(游离)" },
      { "op": "set_property", "side": "do", "target": "/root/Main", "property": "…", "value": "…" },
      { "op": "call", "side": "do", "target": "/root/Main", "method": "add_child", "args": ["«new»"] }
    ],
    "undo_available": true } }
```

- `steps` 是**数组**，`step_count` 是它的长度。两者不可互换（早期实现里 `steps` 被写成整数，
  导致按数组解析的客户端直接崩——那是 bug，不是选择）。
- `steps[i].target` 用的是 3.3.1 的**逻辑路径**，与真实执行时 `scene.tree.get` 给的路径同源。
  计划里能看懂的路径，执行后还能用同一串路径找到那个节点。
- 计划就是把 `begin()` 换成 `begin_dry_run()` 之后**同一串登记代码**的产物，所以
  "计划说的"与"真做的"不可能漂移。详见 07 §2。

**为什么 `steps` 必须 duplicate 才能交出去**：`steps` 一开始又出过一种错——**交付之后变空数组**。
根因不在契约，在 Godot 的容器语义：`Array::clear()` **不触发写时复制**，而计划对象是
"读一次就交出去"的生命周期（`take()` 之后顺手 `clear()` 释放）。于是调用方拿到的那份
`steps` 与内部 `steps_` 是**同一块缓冲**，`take()` 里的 `clear()` 就地把它清空，
序列化出来就是 `"steps": []`（或某些路径下变成 `"steps": 5`）。

修法只有一条：**交出去之前 `steps_.duplicate()`**。规矩写在这里，是因为它不只属于
`dry_run`——任何"把内部 `Array`/`Dictionary` 塞进返回值，然后释放或复用内部容器"的地方
都适用。判据：**返回值的生命周期大于函数作用域时，容器必须复制或明确交出所有权。**
只交出 `Variant` 的引用计数副本不算（那只是让缓冲更长寿，没让它独立）。

这条也解释了为什么 `steps` 与 `step_count` 必须分开给：`step_count` 是 int，天然按值，
不会因为容器被清空而变；两个字段"看起来冗余"，实际一个是快照、一个是活引用，
只有前者能保证跨进程边界正确。

### 3.3.3.1 `timeout_ms` 是"事后判定"，不是"真中断"

`tools.call` 的 `timeout_ms`（范围 `[1, max_request_timeout_ms]`，上限 30000）**不抢占正在跑的工具**。
它的真实语义是：

1. 请求进队列时记下 `deadline = now + timeout_ms`；
2. 工具**执行前**查一次 deadline，已过就直接回 `timeout`（这时 `interrupted: true`）；
3. 工具**执行后**再查一次，已过就**不报成功**，而是回 `-32001 timeout` 且
   `completed: true`、`interrupted: false` —— **不谎称被中断**（工具确实跑完了，`result` 里带着结果，
   但调用方按超时处理）。

真机实测（`engine.classdb.describe {class:Node3D, detail:all}`，真实耗时 1 ms）：

```json
{"by": "timeout", "completed": true, "elapsed_ms": 1, "error_name": "timeout",
 "interrupted": false,
 "hint": "长任务改用异步工具；或提高 params.timeout_ms（上限 30000）"}
```

为什么不做真中断：工具是 C++ 同步函数，唯一能"中断"的方式是在工具内部轮询中断标志，
而每个工具都要为此写检查点（写场景写到一半被中断反而更危险）。当前阶段诚实的做法是
**事后判定 + 如实报告 `interrupted:false`**，等 M4 任务队列（worker 线程 + 可取消任务）
落地后再谈抢占。`$/cancel` 同理：它能摘掉还在队列里的请求，摘不掉已经在跑的。

### 3.3.4 错误必须能自纠（真模型实测倒逼出来的规则）

考虑清楚一件事：**调用我们工具的不是人，是模型。** 模型看不到源码，只能看
`message` 和 `data`。所以错误返回的第一职责不是"记录发生了什么"，而是
**让模型下一轮能改对**。

实测证据（2026-11-16，`deepseek-v4.1-flash-1017`，任务"把 Box 移到 (2.5,1,0)"）：
模型依次尝试了 `[2.5,1,0]`、`"(2.5, 1, 0)"`、`{"x":2.5,"y":1,"z":0}` 三种写法，全被拒；
因为 hint 是通用模板（"data.schema 给出该参数的 JSON Schema"），它**不知道怎么改**，
于是第 7、8 轮重复了同一个错误写法，直到轮次耗尽。任务失败，但实现本身没错——
错的是错误信息什么都没告诉它。

因此 `invalid_params`（尤其是属性值类型不匹配）必须带这六个键：

| 键 | 内容 | 例 |
|---|---|---|
| `property` | 出错的属性名 | `"position"` |
| `expected` | 目标 Variant 类型名 | `"Vector3"` |
| `got` | 收到的 JSON 类型名 | `"Array"` / `"String"` / `"Dictionary"` |
| `accepts` | 该类型接受的**全部**形状（简短字符串数组） | `["[x, y, z] 数组", "{\"x\":..,\"y\":..,\"z\":..} 对象"]` |
| `example` | **一个能直接粘贴的完整属性字典** | `{"position": [2.5, 1, 0]}` |
| `schema` | 若是工具参数错，给出该参数的 JSON Schema | — |

`message` 里也要写清接受什么形状，不能只说"需要 Vector3，收到 Array"：

```
属性 "position" 需要 Vector3；接受 [x, y, z] 数组或 {"x":..,"y":..,"z":..} 对象，收到 Array
```

hint 给可执行的一句：`按 data.example 的形状重发；data.accepts 列出全部可接受形状`。

**`example` 是这六个键里最重要的一个。** "给例子"比"讲规则"有效：模型下一轮
几乎一定会照抄那个形状。这也是为什么 `example` 必须用**本次调用里真实出现的属性名**
生成，而不是给一个通用的 `{"vector": [1,2,3]}`。

同理，工具级的参数错误（`-32602`）也遵守这条：说清哪个参数、期望什么、给个例子。
"拒绝"不是终点，"拒绝 + 怎么改对"才是。

> **3.4–3.7 是"设计面"，不是现状。** 下面四节列的是**打算做**的工具面，
> 其中相当一部分还没进 `specs/tools/*.toml`（真正的事实来源），更没有实现。
> 当前状态：规格 **114 个**（`scene.toml` 28 / `resource.toml` 16 / `editor_ui.toml` 28 /
> `runtime.toml` 6 / `logs.toml` 2 / `script.toml` 5 / `animation.toml` 11 / `tilemap.toml` 6 /
> `audio.toml` 9 / `material.toml` 3；按名字首段统计见生成器），**全部已实现**。
> 真机可见数：只读档 33 个、写档 96 个、危险档 108 个（`--agent-allow-danger`；
> T3 工具 13 个只在危险档可见，另 4 个是 runtime 的控制/注入/步进；`engine.classdb.call` /
> `set` 只在 full 档，full 档编辑器内 110 个）。
> 要写代码或调工具，以 `specs/tools/*.toml` 与真机 `tools.list` 为准，别照这里敲名字。

#### 设计面 vs 现状（读下面 §3.4–§3.7 的表之前必须先看这张）

§3.4–§3.7 的表是**设计面**：它们描述的是这套工具面最终应该长什么样，包含若干
还没进 `specs/tools/*.toml` 的名字。权威清单永远是 specs（`python tools/gen-schema.py --check`
会告诉你当前有几个工具、几个参数），**不是这几张表**。

| 命名空间 | specs 里现有（114 个） | 本文件后续表里出现、但**尚未进 specs** 的名字 |
|---|---|---|
| `scene` | `tree.get` `node.get` `node.find` `node.create` `node.set` `node.delete` `node.reparent` `node.rename` `node.duplicate` `node.group.add/remove` `signal.connect/disconnect/emit` `instantiate` `save` `new` | `node.call`（刻意不单独实现，用 full 档 `engine.classdb.call`） |
| `animation` | `list` `play` `seek` `stop` `queue` `blend`、`clip.create`、`track.add`、`keyframe.list/set/remove` | — |
| `tilemap` / `gridmap` | `tilemap.get_cell/set_cell/paint`、`gridmap.get_cell/set_cell/paint` | `tilemap.clear` `gridmap.clear` `tilemap.get_used_cells` |
| `audio` | `bus.list` `bus.set` `bus.create/delete`、`effect.add/remove/set`、`layout.save/load` | `bus.move` `effect.move` |
| `engine` | `info` `stats` `classdb.describe` `classdb.create` `classdb.call` `classdb.set` `settings.set` `quit` `script.eval` | `settings.get` |
| `resource` | `info` `list` `get` `set` `reimport` `load` `save` `create` `release` `material.get` `material.set` `material.texture` | — |
| `fs` | `read` `write` `delete` | — |
| `render` | `screenshot` | `viewport_info` |
| `script` | `create` `patch` `test_run` `check` | `run_file` `attach` |
| `logs` | `list` `read` | — |
| `editor` | `undo` `redo` `selection.get` `scene.open` `run.scene` | `history` `open_scene` `reload_scene` `select` `inspect` `save_all` |
| `editor_ui` | 28 个（见 `specs/tools/editor_ui.toml`；其中 6 个 T3 危险工具只在危险档可见，已全部实现） | — |
| `input` | —（0 个，T3 输入注入在设计上不做，见 docs/14） | `key` `mouse` `action_press` `action_release` `wait_frames` |

为什么保留这张设计面而不是删掉：它记录的是"当初为什么这样切命名空间"，删了就只剩当前
状态、没有方向。但**任何"有哪些工具"的结论都必须回到 specs 或 `tools.list` 去取**——
真机 `tools.list` 现在回报只读档 33 个、写档 96 个、危险档 108 个、full 档在编辑器里 110 个：
启动档决定可见性；full 档少掉的 4 个是 runtime 的控制/注入/步进（编辑器进程里没有"正在跑的游戏"）。
游戏进程（不带 `--editor`）实测只读档 25 个、写档 49 个。

### 3.4 资源

| 工具 | 说明 | 能力 | undo |
|---|---|---|---|
| `resource.list` | 列项目资源（按类型/目录） | `resource.read` | — |
| `resource.info` | 资源元信息（类型/依赖/大小） | `resource.read` | — |
| `resource.get` | 按句柄读资源实例属性（已实现） | `resource.read` | — |
| `resource.load` | 从 `res://` / `user://` 加载资源，回句柄（已实现；同路径复用句柄，`adopt_ref` 保活） | `resource.read` | — |
| `resource.create` | 新建 Resource 子类实例（已实现；仅 Resource，`dry_run` 不创建） | `resource.write` | 否 |
| `resource.save` | 保存到 `res://`（已实现；确认门 + `dry_run`，`overwrite=false` 遇已存在回 `conflict`） | `resource.write` | 否 |
| `resource.set` | 按句柄改资源实例属性（已实现；不进撤销栈） | `resource.write` | 否 |
| `resource.material.get` | 按句柄或 `path` 读材质属性（已实现；最多 256 项；`property` 支持 `next_pass.albedo_color` 这类点号深层路径） | `resource.read` | — |
| `resource.material.set` | 按句柄或 `path` 改材质属性（已实现；确认门 + `dry_run`，不进撤销栈；点号深层路径同样适用） | `resource.write` | 否 |
| `resource.release` | 释放当前会话句柄租约（已实现；最后一份回收游离资源） | `resource.read` | — |
| `fs.delete` | 删项目文件/目录（沙箱；需确认，不进撤销栈） | `fs.write` | 否 |
| `resource.read_file` / `write_file` | 原始文件（沙箱） | `fs.read` / `fs.write` | 否 |

> **当前阶段不允许"假 async"。** `async = true` 的语义是"立刻回 `task_id`，
> 真活在后台继续，进度走 `$/progress`、结束走 `task.finished`"——它是一整套任务队列
> （M4）的承诺，不是响应里多一个字段。在任务队列落地之前，**任何标了 `async` 却同步
> 阻塞做完、然后回一个恒空的 `task_id` 的工具都是违约**：agent 会拿这个 `task_id` 去轮询，
> 轮询不到，于是把"引擎慢"误判成"协议坏了"，白白烧掉轮次。
>
> **已经发生过的真实案例（留作判例）：** `resource.reimport` 的 spec 曾标 `async = true`，
> 实现却是同步调 `EditorFileSystem::reimport_files()`（它本身阻塞，没有可等待的句柄）。
> 收尾方式是①：spec 改成 `async = false`，响应里删掉 `queued` / `task_id`，
> 改报 `reimported` + `blocked_ms`（真阻塞了多久，agent 据此判断该不该拆批）。
>
> 判据可以照这个抄：**响应里不返回恒空的 `task_id`**——宁可少一个键，也不给一个恒空的键
> （恒空字段是"诱导轮询"的陷阱，`scene.node.create` 早先删掉 `task_id` 也是同一个理由）。
> 要么真异步（等 M4 任务队列），要么诚实地标同步并把阻塞时长报出来。

### 3.5 脚本

| 工具 | 说明 | 能力 |
|---|---|---|
| `script.check` | 语法/类型检查（不执行） | `script.read` |
| `script.eval` | 求值一个**表达式**（`Expression`） | `engine.script` |
| `script.run_file` | 运行脚本文件 | `engine.script` |
| `script.attach` | 给节点挂脚本 | `scene.write` |

> **现状**：`script` 命名空间里已落地的是 `script.check` / `script.create` / `script.patch` /
> `script.test_run`（见 §3.10），上表的 `eval` / `run_file` / `attach` 仍是设计面。

> 注意 `script.eval` 只走 `core/math/expression.h:251-253`
> （`Expression::parse` / `execute`），**不是** GDScript 完整求值。
> 真正的 GDScript 执行走 `script.run_file`，在独立 `GDScript` 实例里跑，
> 需要显式能力位 `engine.script`。

### 3.6 编辑器（仅 `target=editor`）

| 工具 | 说明 | 能力 | undo |
|---|---|---|---|
| `editor.undo` / `redo` | 撤销/重做 | `editor.undo` | — |
| `editor.history` | 撤销栈概览 | `editor.undo` | — |
| `editor.open_scene` / `reload_scene` | 打开/重载 | `editor.scene` | 否 |
| `editor.select` | 选中节点 | `editor.select` | 否 |
| `editor.inspect` | 检查器定位 | `editor.select` | 否 |
| `editor.save_all` | 保存全部 | `editor.scene` | 否 |
| `editor.run_scene` / `stop` | 运行/停止 | `editor.run` | 否 |
| `editor_ui.screenshot` | 编辑器画面截图，可裁 region / 叠点击标记 / `save_to` 落 PNG | `render.read` | — |
| `editor_ui.main_screen.switch` | 切 2D/3D/Script/AssetLib | `editor.ui.write` | 否 |

### 3.7 输入与渲染

| 工具 | 说明 | 能力 | undo |
|---|---|---|---|
| `input.key` / `input.mouse` | 注入输入事件 | `input` | — |
| `input.action_press` / `release` | 动作输入 | `input` | — |
| `input.wait_frames` | 等 N 帧（阻塞语义，异步实现） | `input` | — |
| `render.screenshot` | 视口截图；`view=current|top|front|right|back`（固定视角只在编辑器 3D 主视口，截完恢复相机）、`save_to` 落 PNG、大图走二进制帧 | `render.read` | — |
| `render.viewport_info` | 视口尺寸/格式 | `render.read` | — |

### 3.8 运行时自证（`runtime`，只在游戏进程）

改完场景要能证明"跑起来是对的"。这一组工具读的是**运行中的状态**，不是编辑器里的文档：

| 工具 | 说明 | 能力 | undo |
|---|---|---|---|
| `runtime.state.get` | 帧号/时间缩放/是否冻结/是否暂停/主场景 + 任意节点实时属性；不传 `paths` 只回 meta | `scene.read` | — |
| `runtime.action.list` | 列出 `InputMap` 全部动作名（注入前先查，避免拼错） | `engine.read` | — |
| `runtime.time.set` | 缩放/冻结时钟；`dry_run` 先看 would-be 值 | `engine.control` | 否 |
| `runtime.action.press` | 按下动作并保持给定强度 | `input` | — |
| `runtime.action.release` | 松开动作 | `input` | — |
| `runtime.step` | **async**：等 N 个进程帧，立刻回 `task_id`，进度 `task.progress`、完成 `task.finished` | `engine.control` | — |

三条设计约束：

- **不新增能力位**：读侧复用 `scene.read` / `engine.read`，控制复用 `engine.control`，注入复用 `input`。
  `engine.control` 与 `input` 本来就在危险档里，所以这四个控制/注入/步进工具只在 `--agent-allow-danger` 下出现。
- **编辑器进程隐藏控制/注入**（第三道门槛，见 §7 与 05 §"三道门槛"）：冻住编辑器自己的 `SceneTree`
  是事实层不可用，不是策略限制。
- **步进必须异步**：同步工具没法在一帧内等 N 帧（等就是卡死主线程）。`runtime.step` 走
  `event/TaskQueue` 的帧门控任务，一帧只记一次，调用本身立刻返回。

**合计 T1 = 约 60 个**（v1 目标），有空间加到 90；当前 spec 已登记 37 个 T1。

### 3.9 日志（`logs`，2 个工具，T1）

能力位 `engine.read`（**只读档就可见**，不新增能力位）；两个工具都 `undo = false`、`dry_run = false`、`async = false`。
来源是**写死的两个文件**，没有"传任意路径"的开口：

| `source` | 文件 |
|---|---|
| `editor`（默认） | `user://logs/godot.log` |
| `agent` | `user://logs/agenthost.log` |

| 工具 | 参数 | 返回 | 错误码 |
|---|---|---|---|
| `logs.list` | 无 | `files[]`：`{source, path, size_bytes, exists}`，顺序固定 `editor`、`agent` | 无（文件不存在不是错误） |
| `logs.read` | `source`（enum，默认 `editor`）、`lines`（int，默认 200，1..5000）、`level`（enum，默认 `all`，另 `error` / `warning`） | `source` `path` `lines` `total_lines` `truncated` `size_bytes` `exists` | `-32602` |

三条行为约定（写客户端之前先看）：

- **文件不存在不是错误**，也**绝不创建文件**：回 `exists: false`、`lines: []`、`total_lines: 0`、
  `size_bytes: 0`，信封仍然是成功。
- `total_lines` 是**文件总行数**，不是本次返回的条数；`truncated` 表示"上面还有没返回的行"
  （被 `lines` 上限截断，或被 4 MiB 的尾部扫描窗口截断）。
- `level` 是**按行文本匹配** `ERROR` / `WARNING`，不是结构化解析日志格式。日志里一行 `ERROR`
  都没有时，`level="error"` 会回空数组——这正是 logs 套件那条"空过"WARN 的来源。

### 3.10 脚本工具（`script.*`，5 个工具）

一条链：`check` 先验 → `create` 落盘 → `patch` 改文 → `test_run` 当场跑。

| 工具 | 能力位 | 参数 | 返回 | 错误码 |
|---|---|---|---|---|
| `script.create` | `fs.write`（写档） | `path`（必填，`res://` 下的 `.gd`）、`content`（必填，≤4 MiB）、`overwrite`（bool，默认 false） | `path` `created` `overwritten` `bytes_written` `sha256` | `-32007` / `-32014` / `-32012` / `-32013` / `-32011` / `-32602` |
| `script.patch` | `fs.write`（写档） | `path`（必填）、`old`（必填，非空）、`new`（必填，可空）、`replace_all`（bool，默认 false） | `path` `replacements` `bytes_before` `bytes_after` `sha256_before` `sha256_after` | `-32007` / `-32011` / `-32014` / `-32013` / `-32602` |
| `script.test_run` | `engine.script`（**危险档**） | `path`（必填）、`timeout_ms`（int，默认 5000，1..60000） | `path` `ok` `result` `logs` `truncated` `ms` | `-32007` / `-32011` / `-32602` |
| `script.check` | `script.read`（T1） | `path`（必填，`res://` 下的 `.gd`） | `path` `valid` `error_code` `error_name` `checked_bytes` `lines` `structured_errors` `errors` `error_count` `detail` | `-32007` / `-32602` / `-32011` |

- `create` 不解析语法；已存在默认 `-32014 conflict`（`data.reason=already_exists`），
  `overwrite=true` 才覆盖且要确认（`-32012`，与 `fs.write` 同一套确认门）。
  `dry_run` 不落盘、不触发确认门，返回 `would_write_bytes`。
- `patch` 按**原文精确替换**：默认 `old` 必须全文恰好匹配一次；0 次回 `-32011`
  （`data.count=0`），多次回 `-32014`（`data.count=N`），`replace_all=true` 才全改。
  `old` 等于整份文件时拒绝（`whole_file_replace`）：整文替换走 `fs.write` /
  `create(overwrite=true)`，不能拿 patch 绕过确认门。patch 本身不设确认门。
- `test_run` 三相位 `load` → `instantiate` → `call`：在引擎进程内实例化 `GDScript`
  再调 `run()`，`-32011` 的 `data.phase` 就是这个相位名（带 `detail` / `logs` / `ms`）。
- `check` 用**一份全新的 GDScript 实例** `set_source_code()` 后 `Script::reload()`，
  走 parse → analyze → compile，但**不执行**脚本、也不实例化用户类。`valid=false` 时
  `error_code` 是引擎错误码；同时单独跑 `GDScriptParser` + `GDScriptAnalyzer`，把
  `parser.get_errors()` 的逐条错误放进 `errors[]`（每条带 `line` / `column` /
  `end_line` / `end_column` / `message`），`structured_errors=true`。parser/analyzer
  都没报错时再跑 `GDScriptCompiler`，compile 失败会追加一条带 `stage="compile"` 的
  错误（同样有行号），所以不再有"只有错误码、没有位置"的编译错误。
- `-32007` 带 `data.path` 与 `data.reason`；`-32602` 带 `data.param` / `min` / `max` / `got`。
- `test_run` 的 `logs` 上限 **200 行、单行 500 字符**，只采发起调用那个线程的输出
  （自定义 `Logger` sink）。
- `test_run` 的 `timeout_ms` **只在开始前校验预算**，脚本一旦开跑就**不掐断**——超预算只
  如实回报 `ms`（script 套件那条 WARN 说的就是这个）。不要把它当 `tools.call` 的
  `timeout_ms` 用。
- **write-then-run 必须看见新内容**：`ResourceLoader` 的 `CACHE_MODE_REUSE` 会无条件回
  缓存资源（不按 mtime 失效），所以 `test_run` 先比对磁盘源文本，不一致就用
  `CACHE_MODE_IGNORE` 重新加载（docs/16 §7.65）。

### 3.11 P5 域宽度（animation / tilemap+gridmap / audio / material，22 个工具）

四类"最小闭环"：能读、能改、能验证。它们都不新增能力位，复用已有的 `scene.read` /
`scene.write` / `engine.read` / `resource.read` / `resource.write`。

| 工具 | 能力位 | tier | undo | 干什么 |
|---|---|---|---|---|
| `animation.list` | `scene.read` | T1 | — | 列 `AnimationPlayer` 的动画名、长度、循环、current、playing、speed |
| `animation.play` | `scene.write` | T2 | ✅ | 播放指定动画；调用前快照 current/position/playing 进 UndoRedo（无撤销栈时降级） |
| `animation.seek` | `scene.write` | T2 | ✅ | 切到该动画并定位到指定秒数，越界回 `-32602` 带 `max`；可撤销 |
| `animation.stop` | `scene.write` | T2 | ✅ | 停止（`keep_state=true` 保留姿态）；可撤销 |
| `animation.queue` | `scene.write` | T2 | ✅ | 入队/清空队列；撤销恢复原队列 |
| `animation.blend` | `scene.write` | T2 | ✅ | 默认或 from→to 混合时间；撤销恢复旧值 |
| `tilemap.get_cell` | `scene.read` | T1 | — | 读 TileMap/TileMapLayer 单格（source_id、atlas、alternative、empty） |
| `tilemap.set_cell` | `scene.write` | T2 | ✅ | 写单格，Do/Undo 两条 `add_call` 进同一事务 |
| `gridmap.get_cell` | `scene.read` | T1 | — | 读 GridMap 单格（item、orientation） |
| `gridmap.set_cell` | `scene.write` | T2 | ✅ | 写单格，`set_cell_item` 进撤销事务 |
| `audio.bus.list` | `engine.read` | T1 | — | 列 `AudioServer` 总线（名字、索引、音量、静音、solo） |
| `audio.bus.set` | `scene.write` | T2 | 否 | 只改 `volume_db` / `mute`，不建删总线 |
| `resource.material.get` | `resource.read` | T1 | — | 按句柄或 `path` 读 `Material` 属性（最多 256，带 `missing_properties` / `truncated`）；支持点号深层路径 |
| `resource.material.set` | `resource.write` | T2 | 否 | 按句柄或 `path` 改 `Material` 属性；确认门 + `dry_run`，`save=true` 立即落盘 |
| `resource.material.texture` | `resource.write` | T2 | 否 | 换/清贴图槽；确认门，`save=true` 立即落盘 |

四条实现约束（都是真机踩出来的）：

1. **tilemap/gridmap 的撤销动作名必须带 `[agent] ` 前缀**，否则
   `editor.undo(agent_only=true)` 过滤不到，写入看起来成功、撤销却回 `precondition_failed`。
2. **TileMapLayer 只接受 `layer=0`**；多层的 `layer` 只对 `TileMap` 生效，越界先拒。
3. **材质按 path 打开必须跨调用保活**：`ResourceLoader` 的缓存只存弱引用，`Ref` 一析构
   资源就被摘掉；每次调用重新 load 会让 `set` 改副本、下一次 `get` 又读回磁盘旧值。
   工具内用一张强引用缓存让同一进程里的 path 指向同一实例；缓存必须在模块反初始化时
   清掉（`clear_material_cache()`），否则静态析构晚于引擎析构，正常退出码会变成
   `0xC000013A`（docs/16 §7.72）。默认只改**进程内实例**；`save=true` 时改完立即
   `ResourceSaver::save` 写回材质路径，句柄目标没有可写路径先回 `-32011`。
4. **animation 的五个播放状态工具也进 UndoRedo**：调用前把 current/position/playing
   （queue 则把整个队列）拍成快照，撤销回到调用前；没有撤销栈的游戏进程自动降级，
   回包 `undo_recorded=false`、`undo_seq=0`。这样"试播 → 撤销"不会断链。

### 3.12 P9 粒度补齐（UI 菜单/控件、动画关键帧、音频布局、脚本检查，11 个工具）

P5 解决"有没有"，P9 解决"够不够细"：命令面板覆盖不到的菜单项、Tree/ItemList 的条目选择、
动画资源本身（而不是播放状态）、总线布局落盘/加载、以及不执行脚本的语法检查。

| 工具 | 能力位 | tier | undo | 干什么 |
|---|---|---|---|---|
| `editor_ui.menu.run` | `editor.ui.write` | T2 | 否 | 按菜单标题 + 条目文字/id/index 执行菜单项；destructive 走确认门，会弹框的要 `allow_risk` |
| `editor_ui.control.list` | `editor.ui.read` | T1 | — | 枚举可见控件；`selectable_only` 只看 Tree/ItemList/OptionButton/TabBar |
| `editor_ui.control.select` | `editor.ui.write` | T2 | 否 | 选中条目并触发 `item_selected` / `tab_selected`；只选择不伪造鼠标 |
| `animation.clip.create` | `scene.write` | T2 | ✅ | 新建/覆盖 Animation（默认库不存在时一并建） |
| `animation.track.add` | `scene.write` | T2 | ✅ | 加轨道：value/position_3d/rotation_3d/scale_3d/blend_shape/method/bezier/audio/animation |
| `animation.keyframe.list` | `scene.read` | T1 | — | 列轨道与关键帧（时间/值/过渡） |
| `animation.keyframe.set` | `scene.write` | T2 | ✅ | 插入或修改关键帧；`value_type=auto` 按轨道类型推断 |
| `animation.keyframe.remove` | `scene.write` | T2 | ✅ | 按 `key_index` 或精确 `time` 删除 |
| `audio.layout.save` | `resource.write` | T2 | 否 | 把当前 AudioServer 布局写成 `.tres/.res`；确认门 + `overwrite`；`set_default=true` 同步写项目默认布局键 |
| `audio.layout.load` | `resource.write` | T2 | 否 | 从 `.tres/.res` 加载并替换总线表；确认门 |
| `script.check` | `script.read` | T1 | — | parse/analyze/compile，不执行；返回错误码 + `errors[]` 逐条行/列/消息 |

实现约束：

1. **动画写操作用 before/after 两份 Animation 原子替换**，不是逐条 keyframe 操作。
   逐条操作在撤销后下标会错位；原子替换让一次工具调用恰好对应一个撤销步骤，
   `undo_seq` 也必须从 `ToolOutcome` 顶层带出去（不能只塞在 `result` 里）。
2. **TreeItem::select 会发 `item_selected`；ItemList/OptionButton 的 `select()` 不发**。
   工具在选中后补 emit `item_selected`，TabBar 的 `set_current_tab` 自己发
   `tab_selected`——否则面板上挂的刷新处理器不会跑，agent 会以为选择没生效。
   已在真窗口枚举到 Scene/Inspector 的 `Tree` 与多处 `TabBar`，并对 Scene 树的
   根条目执行 `control.select`（`selected:true`，回显 `text:"Main"`）。
3. **菜单执行走 `PopupMenu::activate_item`**，与用户点菜单项是同一条引擎路径；
   风险关键词表是启发式（quit/delete/save/export/reload…），destructive 必须确认，
   opens_dialog 只需 `allow_risk`。菜单栏枚举要同时认两种挂法：完整菜单把
   `PopupMenu` 直接 `add_child` 到 `MenuBar`（标题是 `Node::get_name()`），紧凑模式
   才包一层 `MenuButton`；只找 `MenuButton` 会在真窗口里得到空菜单树（headless
   本来就没有菜单，所以这个 bug 只在带窗口时暴露）。已在真窗口验证
   `Project/Project Settings...` 打开对话框并回读 `editor_ui.dialog.list`。
4. **`next_pass` 这类深层路径用点号**（`next_pass.albedo_color`），不用 `/`：
   shader uniform 的属性名本身就是 `shader_parameter/color`，`/` 会打架。
5. **`audio.layout.save` 默认不改 ProjectSettings 的默认布局键**：保存是保存；
   `set_default=true` 才把 `audio/buses/default_bus_layout` 指向新文件并 `save()`
   写 `project.godot`，写失败会回 `precondition_failed` 并还原内存里的旧值。
   load 会丢掉运行时改过的音量/静音/效果器，所以必须确认。

## 4. T2 反射桥

命名一律带 `engine.classdb.` 前缀（它与 `engine.read` 这类能力位同域，不另起顶层 `classdb.*`）：

```
engine.classdb.list      { filter?: "Node*", api_type?: "core|editor" }  → [name…]   # 未实现
engine.classdb.describe  { class, include_inherited?: bool }             → { methods, properties, signals, enums, constants }
engine.classdb.call      { handle, method, args? }                       → { handle, method, argc, return_type, value }   # 已实现（full 档）
engine.classdb.set       { handle, property, value, value_type?: "auto|string|int|float|bool|json" } → { old_value, new_value, changed }  # 已实现（full 档）
engine.classdb.create    { class, properties? }                             → { handle, class, inherits, is_resource, is_refcounted, properties_applied }   # 已实现（T3）
```

**`engine.classdb.describe`（T1，能力位 `engine.read`）、`create`（T3，`engine.reflect.create`）、
`call`/`set`（T3，`engine.reflect.call` / `.write`，仅 full 档）均已登记进 specs 并实现。**
`create` 的 `properties` 是**属性包不是构造参数**：ClassDB 对原生类没有可变构造函数，
实例化后逐个 `set`；任一属性不存在/只读/类型不兼容就释放刚造出的对象并回 `-32602`
（`data.property/expected/got`），不会留下半成品句柄。`can_instantiate` 守卫拒绝抽象类；
`dry_run` 回 `{class, inherits, would_create:true, properties:[名字]}` 不真的实例化。
游离对象的保活由句柄表接管（`HandleTable::acquire_owned`，见 docs/16 §7.57）。

`call` / `set` 的执行边界：只接受已存在的方法/属性；对象参数用句柄整数传入；
参数按 `MethodInfo` 的 `PropertyInfo` 收敛（JSON 数字不会静默变成错误类型），
每次真调用/真写入都回 `-32012` 要确认；写入不进 UndoRedo。`call` 允许默认参数
（`[required, total]` 区间），拒绝越界参数个数。能力位刻意分级：`create` 是有界的
"实例化一个对象"，已在危险档授予（`--agent-allow-danger`）；`call`/`set`
（执行任意方法/写任意属性）只留通配档（`--agent-allow-all`），见 docs/07 §1。
`list` 仍未实现；`instantiate` 被 `create` 取代。

`engine.classdb.describe` 的输出是**直接可用的 JSON Schema 素材**：

```json
{
  "class": "Node3D",
  "inherits": "Node",
  "methods": [
    { "name": "look_at", "args": [
        { "name": "target", "type": "Vector3", "default": null },
        { "name": "up", "type": "Vector3", "default": [0,1,0] },
        { "name": "use_model_front", "type": "bool", "default": false } ],
      "returns": "void" }
  ],
  "properties": [
    { "name": "position", "type": "Vector3", "hint": "none" },
    { "name": "visible", "type": "bool" }
  ],
  "signals": [ { "name": "visibility_changed", "args": [] } ],
  "enums": { "RotationEditMode": { "ROTATION_EDIT_MODE_EULER": 0, "ROTATION_EDIT_MODE_QUATERNION": 1 } }
}
```

### schema 生成：`MethodInfo` → JSON Schema

`ClassDB::get_method_list`（`core/object/class_db.h:477`）返回 `MethodInfo`，
其中 `arguments` 是 `PropertyInfo`（含 `name`、`type`、`hint`、`usage`）。
映射表：

| Godot 类型 | JSON Schema | 说明 |
|---|---|---|
| `bool` | `{"type":"boolean"}` | |
| `int` | `{"type":"integer"}` | 64 位 |
| `float` | `{"type":"number"}` | |
| `String` / `StringName` | `{"type":"string"}` | |
| `Vector2/3/4/2i/3i/4i` | `{"type":"array","items":{"type":"number"},"minItems":N,"maxItems":N}` | N = 分量数 |
| `Color` | `{"type":"array","minItems":3,"maxItems":4,"items":{"type":"number"}}` | 允许 RGB 或 RGBA |
| `Rect2` / `AABB` / `Transform2D/3D` | 嵌套数组 | 有 `minItems/maxItems` |
| `NodePath` | `{"type":"string"}` | 相对/绝对路径 |
| `Object*` | `{"type":"integer","description":"ObjectID"} `| 句柄 |
| `Resource*` | `{"type":"integer","description":"lease id"}` | 租约 |
| `Array` | `{"type":"array"}` | 元素未知 |
| `Dictionary` | `{"type":"object"}` | |
| `Callable` / `Signal` | **不支持** | 返回 `unsupported`，不许 JSON 表达 |
| `PackedByteArray` | `{"type":"string","contentEncoding":"base64"}` 或 blob | 大块走 §8 |
| 其他 `Packed*Array` | `{"type":"array"}` | |
| 枚举（`hint == PROPERTY_HINT_ENUM`） | `{"type":"string","enum":[...]}` | 用名字不用数字 |

默认值直接写进 `default`——**agent 因此可以完全省略可选参数**，
这是减少往返次数最有效的手段。

`Callable` / `Signal` 不能序列化 → 这两个参数必须显式 `null`，
或者由 T1 工具提供受控封装（如 `scene.signal.connect` 只接受"方法名字符串"）。

## 5. 每个工具必须声明的元数据

```cpp
// tools/tool.h
struct ToolDef {
    StringName name;            // "scene.node.create"
    String summary;             // 一句话，给 LLM 看的
    String description;         // 详细说明（何时不要用）
    CapabilitySet capabilities; // {"scene.write"}；spec 当前每个工具只声明 1 个位
    ThreadAffinity thread = ThreadAffinity::MAIN;
    bool undoable = false;      // 是否进 undo 事务
    bool async_capable = false; // 能否分片执行
    String params_schema_json;  // 生成的 JSON Schema
    int64_t timeout_ms = 30000;
    ToolFn fn;
};
```

**`summary` 和 `description` 是产品的一部分**，不是注释：
LLM 就是靠它们选工具的。写"创建节点"不够，要写
"在指定父节点下创建节点；父节点必须已在场景树中；会进 undo 栈"。

## 6. 反面清单（明确不要做的工具）

| 不要做 | 为什么 |
|---|---|
| `node.set_position` / `node.set_rotation` / … | 一个 `node.set` 带 `properties` 覆盖全部，且批量一次往返 |
| `get_all_properties` 全量返回 | 一个 `Node3D` 有 100+ 属性，噪声淹没信号 → 默认只返回非默认值 + `properties` 白名单 |
| 每帧调用的 `poll_events` | 改用事件推送（05 §10） |
| `execute_arbitrary_cpp` | 没有安全的实现边界；要逃生口用 T2/T3 |
| 一个工具做三件事 | LLM 要猜参数；拆开 |

## 7. 工具面与能力位的对应

见 [07-safety-undo.md](07-safety-undo.md) 与 `specs/capabilities.toml`。
规则：**工具声明的能力位 ⊆ 会话被授予的能力位**，否则 `tools.list` 里看不见、
`tools.call` 返回 `-32005`。看不见比看见但被拒更好——后者浪费一次往返。

除了能力位，还有两道**事实**门槛（见 05 §"三道门槛"）：撤销栈不可用时 `undo=true` 的工具隐藏；
进程类型不适配时隐藏——`editor.*` 能力位在游戏进程隐藏，`runtime` 的 `engine.control`/`input`
在编辑器进程隐藏。两条都在 `dispatch/dispatcher.cpp` 的 `_is_visible()` 里。

## 8. 扩展方式（第三方）

M7 之后：GDExtension 里注册工具 → `AgentHost::register_external_tool()`。
限制：外部工具**不能**标 `undoable`（我们无法为外部副作用生成 undo 操作），
也不能标 `thread=main` 以外的安全等级。这是有意的限制。
