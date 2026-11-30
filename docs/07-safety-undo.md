# 07 · 安全、权限、撤销

核心问题：**agent 会犯错，而且会以你没预料到的方式犯错。** 
架构要在"让它做不了坏事"和"让它在做错后能一键回退"之间取得平衡。

三条腿支撑：**能力位（事前）+ 撤销事务（事后）+ 干跑（事前可预演）**。

## 1. 能力位（Capability）

### 命名与粒度

`specs/capabilities.toml` 是唯一事实来源。分五组：**读、界面、写、危险、反射桥**。
共 **25 个能力位**，下面代码块是 `specs/capabilities.toml` 的 `[group.*]` 全量抄录（25 条，一条不少）：

```toml
# 读：只影响可见性，不给就看不见相关工具
[group.read]
"scene.read"     = "读场景树、节点属性、信号连接"
"resource.read"  = "读资源元信息与依赖"
"fs.read"        = "读项目目录（res:// 与 user://）内文件"
"render.read"    = "截图、视口尺寸、渲染统计"
"script.read"    = "脚本语法检查、符号索引（不执行）"
"engine.read"    = "版本、设置、ClassDB 反射、性能统计"

# 界面：动的是"用户的视线"，不是项目内容（刻意不进 undo）
[group.ui]
"editor.ui.read"  = "读界面状态：主屏幕、工具模式、可见面板、选中项、菜单结构"
"editor.ui.write" = "改视线：切主屏幕/工作面、聚焦、换工具模式、开关面板（不进 undo）"

# 写：会改变项目状态；场景/资源进 undo，文件与游离资源属性不进
[group.write]
"scene.write"     = "增删改节点、换父、节点组、实例化、连/断信号（进同一 UndoRedo action；scene.signal.emit 是例外：它不撤销，归 editor.scene 且走确认门）"
"resource.write"  = "新建/修改资源属性（场景内资源进 undo；按句柄改游离资源属性不进，靠确认门）"
"editor.scene"    = "打开/保存/重载/新建场景；触发信号（会跑已连接脚本，需确认）"
"editor.select"   = "改变编辑器选中项（影响用户视线，但可逆）"
"editor.undo"     = "执行撤销/重做（含清空 agent 自己的历史）"
"undo.inspect"    = "读取撤销栈（agent 想确认上一步做了什么时用）"

# 危险：默认不授予，需要显式打开
[group.danger]
"engine.script"       = "执行任意 GDScript —— 不可撤销，等于放弃全部保证"
"fs.write"            = "写/删项目目录内文件 —— 不进 undo，绕过撤销保证"
"engine.settings.write" = "修改 ProjectSettings —— 影响整个项目，重启才完全生效"
"input"               = "注入输入事件 —— 会驱动真实游戏逻辑，副作用难预测"
"engine.control"      = "退出引擎 / 切换主循环状态"
"editor.run"          = "启动/停止运行游戏"
"editor.ui.input"     = "注入鼠标键盘事件 —— 依赖真实坐标与时序，且会污染用户正在进行的输入"
"editor.ui.dialog"    = "替用户点对话框的确认按钮 —— 可能一步丢掉未保存的工作"

# 反射桥：call/write 等于把整个引擎 API 暴露出去；create 是有界例外（见下）
[group.reflect]
"engine.reflect.call"    = "通过 ClassDB 调用任意方法（只读方法也在内，但无法保证）—— 仅通配档授予"
"engine.reflect.write"   = "通过 ClassDB 调用任意写方法 —— 不进 undo 事务，危险 —— 仅通配档授予"
"engine.reflect.create"  = "动态创建任意类实例（含 Resource/RefCounted）—— 已在危险档授予：仅实例化，不执行方法"
```

`engine.classdb.describe` 只需要 `engine.read`（它是查询）；真正动到反射的 `call`/`set`/`create`
分别要 `engine.reflect.*`——`specs/capabilities.toml` 的 `[escalations]` 把这层映射写死了。

**刻意分级**：`engine.reflect.create`（`engine.classdb.create`，已实现）**已在危险档授予**
（`--agent-allow-danger`，24 个能力位之一）——它只做有界的"实例化一个对象"，
绝不调用任意方法、不执行脚本，`can_instantiate` 守卫挡掉抽象类，与"建一个节点"同量级。
`engine.reflect.call` / `.write` 是对任意对象执行任意方法/写任意属性，与 `engine.script`
一样等于放弃全部保证，仍只留给通配档（`--agent-allow-all`，`"*"`）。
实现见 `dispatch/dispatcher.cpp` 的 `kReflectCreateCapabilities`（单独小数组叠加进危险档，
不破坏 `kDangerCapabilities` 与 `[group.danger]` 逐字对应的不变量）。

**P1 补齐后的执行边界**（2026-11-30）：

- `engine.classdb.call` / `set`（`engine.reflect.call` / `.write`，**仅 full 档**）：
  只接受已存在的方法/属性；`call` 的参数个数按 `MethodBind` 的 `[required, total]`
  校验，对象参数用句柄整数；`set` 的值按属性类型收敛，对象属性走句柄表。
  两者每次真执行/真写入都回 `-32012` 要确认，都不进 UndoRedo。
- `engine.script.eval`（`engine.script`）：只跑 `core/math/Expression`，没有语句、
  循环、函数定义；每次执行都确认，表达式上限 64 KiB。它不是任意代码执行，
  `script.test_run` 仍是唯一的完整脚本口。
- `engine.settings.set`（`engine.settings.write`）：每次确认；`save` 默认 true，
  会写回 `project.godot`；`save=false` 只改当前进程，测试用这条路径避免污染夹具。
- `editor.run.scene`（`editor.run`）：`run` 不需要确认（拉起游戏是用户本来要的），
  `stop` 每次确认（会丢弃运行中的状态）。
- `engine.quit`（`engine.control`）：每次确认；`quit()` 只把退出排进主循环。
- `fs.delete`（`fs.write`）：删除已存在路径每次确认；目录必须 `recursive=true`；
  不跟随符号链接/junction；拒绝删除 `res://` / `user://` 根。

这些确认门和 `scene.node.delete` / `fs.write` 走同一个 dispatcher 权威（`-32012` +
`data.confirm_token`，客户端放进 `params.confirm`，30 秒有效、单次使用）。

### 默认值

| 会话类型 | 默认授予 | 说明 |
|---|---|---|
| `read-only` | 7 个读位（6 个 `*.read` + `editor.ui.read`） | **默认**。启动不带参数就是这个 |
| `editor` | 15 位（7 读 + 8 写，含 `undo.inspect` 与 `editor.ui.write`） | 启动带 `--agent-write` |
| `danger` | 23 位（7 读 + 8 写 + 8 危险去重 + `engine.reflect.create`） | 启动带 `--agent-allow-danger`；**已实现**，T3 测试走这档 |
| `full` | 全部（`*`，含 `reflect.call`/`.write`） | 启动带 `--agent-allow-all`；通配档，测试/CI 用，生产别用 |
| `ci` | `scene.read` `resource.read` `fs.read` `fs.write` `script.read` `engine.read` | 无 UI，用于批量处理；**不含 `render.read`** |

**启动档由启动参数决定，不由 token 决定。** token 是"这次连接想干什么"，
启动参数是"这个进程允许被干什么"。让 token 能把只读进程升成可写进程，
等于把权限上限交给网络对面的客户端——那就不叫上限了。所以 `--agent-write`
缺席时，客户端怎么申请都拿不到写位。

**两层都要求**：启动要给得起（`--agent-write` / `--agent-allow-danger` / `--agent-allow-all`），
会话要要得到（`agent.hello` 的 `requested_capabilities`）。
任何一层没给 → 拒绝。理由是"配置泄露"和"agent 抽风"是两个独立风险，不能合并。

**超出上限是报错，不是静默降级**：请求里含启动档没有的位 → 整条 `agent.hello`
失败，`-32003 capability_denied` + `data.missing`。不做部分授予，理由见 docs/05 §1
（部分成功的握手最难查：agent 会以为"这版本功能不全"而不是"我的权限被削了"）。

### 强制点

```
tools.list   → 过滤掉未授予能力的工具（看不见）
tools.call   → 再校验一次（看不见≠不能猜名字）
execute      → 工具实现里第三次校验（防内部调用绕过）
```

三次校验不是冗余，是深度防御。**K2 验收会打这个**。

### 第二道门槛：撤销能力可用性

能力位不是唯一的可见性判据。工具进不进 `tools.list`，还要过第二道：

```
可见 = (会话有 "*" 或该工具的 capability)   ← 能力位：你被允许做什么（策略）
   AND (工具不需要撤销  或  撤销栈可用)      ← 撤销栈：这引擎现在能不能撤（事实）
```

`specs/tools/*.toml` 里 `undo = true` 的工具（`scene.node.create` / `node.delete` /
`node.set` / `node.reparent` / `signal.connect` …）在撤销栈不可用时**直接不出现**。

- **可用性由 runtime 判定并注入**：编辑器的 `EditorUndoService::is_available()`
  为真；非编辑器构建拿到 `NullUndoService`，恒为假 → 那种构建下所有写工具不可见。
  这是**故意**的，不是缺功能。
- **为什么是隐藏不是报错**：`tools.list` 是 agent 推断能力边界的唯一来源。
  看得见却每次失败的工具会被当成网络/参数问题反复重试；看不见的工具它压根不试。
- **为什么排在能力位之后**：策略允许、事实不具备时仍然不可写。没有撤销的写工具
  给 LLM 用是危险的——一次误删就回不来，而 agent 不会因为"撤不掉"就停止尝试。
- **分层上的讲究**：dispatch 不 include `undo/` 的任何头文件。runtime 认识
  dispatch 与 undo 两侧，把 `{指针, is_available()}` 一起注入；dispatch 只认识
  一个前向声明的指针和一个布尔。这样换掉撤销实现不拖动 dispatch。

实现位置：`dispatch/dispatcher.cpp` 的 `Dispatcher::_is_visible()` 与
`set_undo_service()`；`runtime/agent_runtime.cpp` 的构造过程。

## 2. 撤销事务（核心保证）

### 原则

> **一次工具调用 = 一个 `UndoRedo` action = 一次 Ctrl+Z。**

用户看到的效果：agent 建了 20 个节点，按一次 Ctrl+Z，20 个节点全没了。

### 实现

**以下为已实现接口**（`engine/modules/agenthost/undo/undo_seam.h` 是唯一入口，
实现在 `undo/undo_transaction.cpp` 与 `undo/undo_service.cpp`），不是设想。
`dispatch/` 只认这一个头，永远看不到 `editor/` 的头文件。

```cpp
// undo/undo_seam.h —— 抽象；两个实现：
//   EditorUndoService（TOOLS_ENABLED，委托 EditorUndoRedoManager）
//   NullUndoService  （始终编译，is_available() 恒 false）
class UndoService {
public:
    virtual bool is_available() const = 0;          // 这一层能不能用（false → 写工具不可见）
    virtual bool has_open_transaction() const = 0;  // 用来拒绝嵌套事务

    // 开一个事务。p_action_name 会原样出现在编辑器的撤销历史里（用户能看见），
    // 所以必须是人能读的中文名；**前缀 "[agent] " 是契约**——
    // editor.undo(agent_only=true) 靠它判断"这一步是不是 agent 做的"。
    virtual UndoOutcome begin(const String &p_action_name,
                              UndoMerge p_merge = UndoMerge::Disable) = 0;

    // 成对登记「做什么 / 怎么撤」。写成 do/undo 参数而不是两个函数名，
    // 就是为了让"漏了撤销动作"在调用点一眼可见。
    virtual UndoOutcome add_call(UndoOp p_side, Object *p_object,
                                 const StringName &p_method,
                                 const Vector<Variant> &p_args = {}) = 0;
    virtual UndoOutcome add_property(UndoOp p_side, Object *p_object,
                                     const StringName &p_property,
                                     const Variant &p_value) = 0;
    virtual UndoOutcome add_reference(UndoOp p_side, Object *p_object) = 0;

    virtual UndoOutcome commit(bool p_execute = true) = 0;  // true = 引擎执行 do 侧
    virtual UndoOutcome abort() = 0;                        // 只丢弃，**不回滚**

    virtual UndoOutcome undo() = 0;                          // 作用于编辑器当前历史
    virtual UndoOutcome redo() = 0;                          // 不是本层自建的栈
    virtual bool can_undo() const = 0;
    virtual bool can_redo() const = 0;
    virtual String current_action_name() const = 0;          // undo.inspect 用

    // 干跑：begin_dry_run 之后 add_* 只往计划里写、不碰 UndoRedo，
    // commit() 返回计划本身 —— 同一串登记代码，两种落点。
    virtual UndoOutcome begin_dry_run(const String &p_action_name) = 0;
    virtual bool is_dry_run() const = 0;
    virtual void label_next_step(const String &p_op, const Dictionary &p_fields) = 0;

    virtual Dictionary get_stats() const = 0;                // 进 agent.stats
};
```

为什么是这个形状（三条都是踩过的）：

- **返回 `UndoOutcome` 而不是 `Dictionary`**：调用方必须先看错误。拿一个空
  `Dictionary` 当失败，会让"成功但没数据"和"失败"混在一起。
- **`add_reference` 必须单独存在**：`UndoRedo` 不会替你持有对象所有权。
  `core/object/undo_redo.cpp:39-49` 的 `Operation::delete_reference()` 对非
  `RefCounted` 的对象直接 `memdelete`——**建节点配 `UndoOp::Do`、删节点配
  `UndoOp::Undo`**，少这一条，一次撤销之后重做就是悬垂指针。编辑器自己也是这个配法：
  `editor/docks/scene_tree_dock.cpp:497`/`:601`/`:1689`/`:3971` 建节点时
  `add_do_reference`，`:3016`/`:3038`/`:3479` 删节点时 `add_undo_reference`。
- **`begin_dry_run` 与 `begin` 共用登记路径**：工具实现里**没有**
  `if (dry_run) {…} else {…}`。计划与执行是同一串登记代码的两个落点，
  所以计划不可能与真执行漂移。

### 逆操作表（必须显式，不能自动推导）

Godot 的 `UndoRedo` 不会自动求逆。每个写操作都要同时给出 do 和 undo：

| 操作 | do | undo |
|---|---|---|
| 创建节点 | `parent->add_child(node)` + `node->set_owner(root)` | `node->get_parent()->remove_child(node)`（且持有唯一引用避免立即释放） |
| 删除节点 | `parent->remove_child(node)` | `parent->add_child(node)` + 恢复 `owner`/`index` |
| 设属性 | `node->set(prop, new)` | `node->set(prop, old)` |
| 换父 | `new_parent->add_child(n)` | `old_parent->add_child(n)` + 恢复变换与 index |
| 连信号 | `node->connect(sig, callable)` | `node->disconnect(sig, callable)` |
| 复制子树 | `add_child(dup)` | `remove_child(dup)` |

**这条表就是 `agenthost/tools/builtin/*.cpp` 的规格**。写工具时先查这张表。

这张表**没有**脚本做自动校验（`tools/` 下只有 `check-layout.py`、`gen-protocol.py`、
`gen-schema.py`，没有"撤销表检查器"）。真正起作用的是两处约束：

1. **登记期的参数校验**（`undo/undo_transaction.cpp`）：事务没开、对象为空、
   方法名为空、参数非法时立刻返回 `ERR_INVALID_PARAMETER`——错误暴露在写工具那一侧，
   而不是等用户按 Ctrl+Z 的时候。
2. **dry-run 与真执行共用同一串登记代码**：所以"计划里少了一步 undo"在
   `dry_run: true` 阶段就能看见。这是比静态检查更强的保证——静态检查只能比对表格，
  这里比对的是真会跑的那段代码。

### 撤销历史必须钉在当前编辑场景

`EditorUndoRedoManager` 有**多条历史**：每个打开的场景一条，另有一条全局历史
（`GLOBAL_HISTORY = 0`，`editor/editor_undo_redo_manager.h:45`）。一次 action 归哪条历史，
决定用户按 Ctrl+Z 时它会不会被撤、以及在哪个场景里被撤。

看源码（`editor/editor_undo_redo_manager.cpp:149-156`；为突出相关性，只保留了
`p_custom_context` 这一条主线，其余实参用 `…` 省略，签名本身没改）：

```cpp
void EditorUndoRedoManager::create_action(const String &p_name, UndoRedo::MergeMode p_mode,
                                          Object *p_custom_context, bool p_backward_undo_ops,
                                          bool p_mark_unsaved) {
    create_action_for_history(p_name, INVALID_HISTORY, ...);   // 先挂成"历史未知"
    if (p_custom_context) {
        // This assigns history to pending action.
        get_history_for_object(p_custom_context);              // 只有传了才当场定历史
    }
}
```

**传 `nullptr` 时代码不会报错，历史由第一条 `add_do_*` 的操作数反推**
（`get_history_for_object` 在 `:107-123`，`pending_action.history_id == INVALID_HISTORY`
时由第一个操作数的对象决定）。这个"看起来能跑"的路径有两个真实后果：

1. 我们 `scene.node.create` 的第一步登记是**游离节点的 `keep_alive`
   （`add_do_reference`）**，而游离节点不属于任何场景 → 反推失败，
   `get_history_id_for_object` 给出 `GLOBAL_HISTORY` → **整条 action 落到全局历史**。
2. 接着 `:111` 那句 `ERR_FAIL_COND_V_MSG` 会开始刷
   `UndoRedo history mismatch: expected 0, got 1.`——第一条登记钉下 0（全局），
   第二条登记算出 1（场景），从此**每条 action 至少刷一行 ERROR**。

**真正的危害不是日志**：全局历史与场景无关，于是

> 用户切到另一个场景，按 Ctrl+Z，**撤掉的是 agent 在原来那个场景里的操作**。

用户在 B 场景里工作，撤销却把 A 场景的节点删了——这是"撤销栈跨场景污染"，
违反本文开头那条底线（"agent 做的每件事都能一键回退"隐含的另一半：
**它不能回退掉用户没想到的地方**）。

**纪律**：`undo/undo_transaction.cpp` 的 `create_action(...)` **必须显式传
`get_edited_scene_root()` 作为 `p_custom_context`**，不许依赖隐式推断。
没有打开任何场景时 `begin()` 本来就该失败（见下面边界表），所以不存在
"传不了"的情况。

同类判据（同一个"显式优于推断"原则）：

| 位置 | 必须显式给 | 不给会怎样 |
|---|---|---|
| `create_action` 的 `p_custom_context` | `EditorInterface::get_singleton()->get_edited_scene_root()` | action 落到 `GLOBAL_HISTORY`，跨场景污染 + 刷 mismatch |
| 撤销动作名的前缀 | 常量 `"[agent] "` | `editor.undo(agent_only=true)` 认不出自己的动作，拒绝撤销 |
| 句柄失败的错误码 | `not_found` 与 `stale_handle` 分开 | agent 分不清"你在编数"和"世界变了"，自纠动作错一半 |

### 边界情况（这些是真实会踩的坑）

| 情况 | 处理 |
|---|---|
| **撤销/重做时对象已被释放**（建节点后被撤下树、删节点后变成孤儿） | 用 `add_reference` 把所有权交给撤销栈：建节点配 `UndoOp::Do`、删节点配 `UndoOp::Undo`。依据 `core/object/undo_redo.cpp:39-49`，没有这条引用就是悬垂指针 |
| 编辑器未打开任何场景（`get_edited_scene_root() == nullptr`） | `begin()` 返回 `ERR_UNCONFIGURED` → 工具层映射成 `-32011 precondition_failed`。不做静默失败：静默成功会让 agent 以为节点建好了 |
| 事务还开着就调 `undo()` | 返回 `ERR_BUSY`。撤销栈正在进行别人的 commit 时同样 `ERR_BUSY`——这两种都没有"等一下重试就好了"的保证，agent 应先把当前工具调用做完 |
| 事务未提交就 `abort()` | **只丢弃登记，不回滚已经执行过的 do 操作**。调用方要么在真正改场景前放弃，要么 `commit()` 之后再 `undo()` |
| **批量请求中第 3 个失败** | **没有跨请求回滚**。`batch` 里每个请求独立成功/失败，第 1、2 个的改动**留在场景里**，第 3 个返回错误。要原子性只有两条路：①agent 自己在**一次** `tools.call` 里用 `count` 之类的参数做批量（一个工具调用 = 一个事务）；②等 M4 的事务组（尚未实现）。**别把 batch 当原子的用** |
| `runtime`（非编辑器）模式 | 拿到的永远是 `NullUndoService`：`is_available()` 恒 false → 所有 `undo = true` 的写工具**从 `tools.list` 里消失**（不是"调用时报错"，见 §1 第二道门槛）。运行时没有编辑器撤销栈，这一点不会变 |

**运行时模式的诚实说明**：游戏运行时没有编辑器撤销栈，而我们**也没有**自建
"带快照的简化栈"（曾经想这么做，后来放弃了：一个只有属性/节点增删的简化栈，
在 agent 眼里的行为差异比"根本不提供"更难解释）。所以非编辑器构建下写工具直接不可见。
M0–M4 只支持编辑器模式，这不是暂时的偷懒，而是"没有撤销的写工具不该给 LLM"的直接结论。

## 3. 干跑（dry-run）

```json
{ "method": "scene.node.create",
  "params": { "parent": 123, "type": "Node3D", "name": "X", "dry_run": true } }
```
```json
{ "result": { "dry_run": true, "plan": [
    { "op": "create_node", "type": "Node3D", "name": "X", "parent_path": "/root/Main" },
    { "op": "set_owner", "handle": "«new»", "owner": "/root/Main" },
    { "op": "set_properties", "properties": { "position": [0,0,0] } } ],
  "undo_available": true,
  "warnings": ["/root/Main 下已有同名节点 X，创建后将变为 X2"] } }
```

价值：agent 可以先预演再执行；也可做成"用户确认"的 UI 素材。
**所有 `undoable=true` 的工具必须支持 `dry_run`**（CI 检查）。

## 4. 路径沙箱

| 规则 | 实现 |
|---|---|
| 只允许 `res://` 和 `user://` | 前缀检查 + `ProjectSettings::globalize_path` 归一化 |
| 拒绝 `..` 穿越 | 归一化后比对项目根前缀 |
| 拒绝绝对路径（`C:\…`） | 除非显式 `--agent-allow-absolute` |
| 拒绝符号链接逃逸 | `OS::get_real_path` 后再比对 |
| 写操作额外要求 `fs.write` | 见上 |

**`fs.read` 也要沙箱**：读 `~/.ssh/id_rsa` 是真实风险，不是假想。

## 5. 句柄安全

```cpp
Object *o = Object::get_instance(ObjectID(handle));
if (!o) return err(-32006, "stale_handle", {{"hint", "对象已被释放；用 scene.tree.get 重新取"}});
```

覆盖的失效场景（**两种失败必须分开**，见 `specs/tools/scene.toml` 全局约定第 4 条）：

| 场景 | 错误码 | agent 该做什么 |
|---|---|---|
| 句柄从来没发给本会话（自己编的数、从别的会话抄来的） | `-32007 not_found` | 回头看 `tools.list` / 重新取句柄——"你在编数" |
| agent 删了节点，又用旧 handle 操作 | `-32006 stale_handle` | 重读场景——"世界变了" |
| 场景重新加载（同路径不同对象） | `-32006`（validator 变了） | 重新取 |
| 对象被引擎内部释放 | `-32006` | 重新取 |

**`stale_handle` 不是永久状态。** 实测：`scene.node.delete` 只把节点从树上摘下来，
对象本身被撤销栈的 undo reference 保活着，所以"对象还活着但不在树上"同样算 stale；
**撤销把节点挂回树上之后，同一个句柄号会自动恢复可用**。所以看到 `stale_handle`
的正确反应是"重读场景"，不是"这个号废了"。

两者合成一个码的代价：上面第一行和第二行需要的自纠动作完全不同（一个该改客户端、
一个该改世界观），合成 `-32006` 之后 agent 只会做后者，于是对着一个自己编的句柄
反复重读场景，直到轮次耗尽。

## 6. 确认门（Confirmation Gate）

某些操作即使有能力位也要二次确认。不做 UI 弹窗（会卡住无头场景），
用**协议级确认**：一次拒绝 + 一个一次性 token + 一次带 token 的重发。

### 完整流程（这是实现，不是草图）

```
1. 客户端 tools.call {name, args}
2. 工具发现"这一步不可逆" → 返回 failure(ConfirmationRequired,
        data.confirm_request = "一句人能读的具体动作描述（如：删除 13 个节点）")
   —— 工具**不生成** token，它没有会话身份的概念
3. dispatcher 收到 -32012 + confirm_request：
       - 签发 32 hex token，登记 (peer_id, tool, args_hash, action, expires_at)
       - 回 -32012，data = 工具给的判断依据（risk / risk_why / fix …）
                         + dispatcher 的权威键（tool / action / confirm_token /
                           expires_in_ms）
4. 客户端把 token 原样放进**下一次 tools.call 的 params.confirm**（不是 args 里）重发
5. dispatcher 先校验 token，通过 → pending_confirms_.erase(token)（一次性消耗）
       → 置 ctx.confirmed = true → 调工具
6. 工具看到 ctx.confirmed 就不再要求确认，直接执行
```

`args_hash` 是对**校验并填好默认值之后**的参数（`filled`）算的 FNV-1a：
`filled` 由 `validate_args` 按工具声明顺序生成，与客户端怎么写键序无关，
所以同一个逻辑请求的指纹稳定。参数改一个字符 → `args_changed`，重签发。

### 校验失败的 reason 域（契约固定，客户端按它决定下一步）

| `data.reason` | 含义 | 客户端该做什么 |
|---|---|---|
| `expired` | 超过 30 秒 | 重新申请（原样重发第一个请求） |
| `unknown` | 不认识/已被消耗/伪造 | 重新申请 |
| `peer_mismatch` | 换了一条连接 | 必须由"当初被问的那个人"确认 |
| `tool_changed` | 工具名变了 | 重新规划动作 |
| `args_changed` | 参数变了 = 不是同一件事 | 这正是"小操作拿 token、大操作复用"的防线 |

失败时会**立刻删掉旧 token 并顺带签发一个新的**，所以客户端不必重跑第一步。

### `data.action` 是给人读的句子，不是命令键

实测回包：`"执行命令 editor/reload_saved_scene（风险：destructive；丢弃内存里的修改，
重新从磁盘加载）"`。它的唯一用途是让确认的人看懂"我要替你做什么"——复述一个
`editor/save_scene` 这样的键名对人没有帮助，而键名已经在 `data.tool` 与工具自己的
`data.name` 里了。所以**别拿 `data.action` 和命令键做等值比较**（测试里踩过）。

### 工具侧契约：`ctx.confirmed`

这是接缝上最容易漏的一环：dispatcher 校验通过后必须在 `ToolContext` 里留下
`confirmed = true`，否则工具每轮都会再要一次确认——客户端永远拿不到执行结果，
而每一轮都白耗一个 token（实测踩过）。

规则：**工具只在 `!p_ctx.confirmed` 时要求确认**。

### 工具不得自造令牌（真实死锁，2026-11-18 修复）

确认门只有**一个**权威：dispatcher。工具侧**禁止**自建"签发 + 校验"令牌体系。
曾经 `fs.write`（覆盖已存在文件）与 `scene.node.delete`（删 >10 个节点的子树）
各自用 FNV-1a 混 `peer_id`/句柄/指纹/时间槽算一个私有 token，并声明了一个
`confirm` ParamSpec 让客户端填——结果这两条操作**在协议上永远走不通**：

1. dispatcher 在调工具前就把 `params.confirm` 与 `args.confirm` 都摘走，并
   `args.erase("confirm")`（`dispatch/dispatcher_tools_call.cpp`）。工具从
   `args["confirm"]` 读到的**恒为空** → 判定"没签字" → 恒回 `-32012`。
2. 工具回 `-32012` 时没给 `data.confirm_request`（给的是自造的 `data.confirm_token`
   或 `data.hint`），dispatcher 判成"工具实现错误" → 客户端实际收到 **`-32603`**，
   连"需要确认"这个语义都拿不到。
3. 就算补上 `confirm_request`，工具私令与 dispatcher 用 RandomPCG 签发的令牌
   **永不相等**，带票重发也过不了——两套算法必然漂移。

为什么测试一直没抓到：M3 的 E 组只删 4 个节点（阈值 10 以下）、M4 只写新文件
（不覆盖）、T3 只测 `command.run`/`dialog.accept`（那几条走 `ctx.confirmed`，是好的）。
修复后专门补了 M3 的 E2 组（删 13 节点）与 M4 的 C2 组（覆盖写）把门踩出来。

**硬契约**（写新工具时照抄）：
- 要确认就 `return failure(ConfirmationRequired, data)`，且 `data.confirm_request`
  必须是一句人读的动作描述；**不要**自己生成/校验任何 token。
- 判断"是否已确认"只读 `p_ctx.confirmed`；**不要**声明 `confirm` ParamSpec，
  **不要**读 `args["confirm"]`（那永远是空的）。
- 客户端的签字放在**信封层** `tools.call` 的 `params.confirm`，由 dispatcher 校验、
  消耗、并置 `ctx.confirmed`。工具对令牌的存在一无所知，这才是对的。

### 两种拦截必须分开（真实踩过的坑）

| 情形 | 错误码 | 客户端怎么过 | 为什么 |
|---|---|---|---|
| 不可逆动作（写盘、删未保存内容） | `-32012 confirmation_required` | 带 `params.confirm = token` | 需要**用户**签字 |
| 会弹模态对话框 | `-32011 precondition_failed` | 带 `allow_risk = true`（**顶层参数**，不在 `properties` 里） | 缺的是一个**参数**，不是签字 |

第二行用确认门是错的：dispatcher 收到 `-32012` 却拿不到 `data.confirm_request`
会判成"工具实现错误"（`-32603`）；而就算签了 token，执行时也绕过了
`allow_risk` 的本意（调用方自己签字放行一个会卡住编辑器的动作）。

### `script.create` / `script.patch` 的确认策略

- `script.create` 新建文件不需要确认；**覆盖已存在脚本**与 `fs.write` 同一套确认门
  （`overwrite=true` + `-32012` + `data.confirm_request`）。默认 `overwrite=false`
  时直接回 `-32014 conflict`，让 agent 明确选择"改"还是"覆盖"。
- `script.patch` **不设确认门**：它只按原文精确替换，默认要求 `old` 全文恰好匹配
  一次，0 次 / 多次都不落盘；`dry_run` 可先预演。`old` 等于整份文件时拒绝
  （`whole_file_replace`），整文替换必须走 `fs.write` / `create(overwrite=true)`
  的确认门，不能用 patch 绕过。
- 两者都不进撤销栈（`undo=false`，能力位 `fs.write`）；恢复只能靠版本控制。

### 缓存与上限

- `kConfirmTtlMs = 30000`、`kMaxPendingConfirms = 256`；超上限丢最旧。
- 每次签发/校验顺手清过期项（`_sweep_confirms`），不另起定时器。
- 实测（2026-11-16，危险档）：`command.run editor/save_scene` → `-32012` +
  `risk=destructive` + `confirm_token`；带 token 重试 → `ok=true`。
  `command.run editor/editor_settings`（opens_dialog）→ `-32011` + `fix` 指向
  `allow_risk`。

## 7. 审计日志

每个写操作记一条，落 `user://agent-audit.jsonl`（也可推给控制面存库）：

```json
{"ts":"2026-11-16T03:49:00.123Z","session":"s_7f3a","seq":10231,
 "tool":"scene.node.delete","handle":2345678,"path":"/root/Main/Enemy",
 "undo_seq":8817,"result":"ok","ms":3.1,"dry_run":false}
```

永不记录：参数里的密钥、文件内容全文、截图正文。

## 8. 资源与配额（防止 agent 把机器打爆）

| 限制 | 默认 | 超限行为 |
|---|---|---|
| 单 peer 待处理请求 | 256 | `-32002 busy` |
| 单请求 `timeout_ms` | 30 s | `-32001 timeout` |
| 批量大小 | 64 | `-32602` |
| 单帧字节 | 8 MB | 断开 |
| 资源租约数 | 4096 | LRU 淘汰最旧的 |
| 场景树返回节点数 | 5000 | 截断 + `truncated: true` |
| 主线程单帧工具总耗时 | 4 ms | 记警告，后续工具推到下帧 |
| 并发长任务 | 8 | 排队，FIFO |

数值全部来自 `specs/capabilities.toml` 的 `[quotas]`——改限额要改 spec，不要只改这张表。

## 9. 明确的安全边界（写进 README，别让人误解）

**这个系统保护的是"误操作"，不是"恶意代码"。**

如果 agent 有 `engine.script`，它就能执行任意 GDScript，包括读文件、发网络请求。
能力位能防"手滑"，防不了"决定要这么干"。

真正的隔离要靠进程/容器边界（那是另一个项目）。这里做到的是：
- 默认只读
- 危险能力双重显式开启
- 所有可撤销的操作真的可撤销
- 有审计日志能追

## 10. 验收（对应 M3 的 gate）

1. `read-only` 会话：`tools.list` 里没有写工具；猜名字直接调 → `-32005`
2. 建 20 个节点 → 一次 `editor.undo` → 20 个全消失
3. 删除节点 → `editor.undo` → 节点回来，`owner` 和 `index` 都对
4. 拿已删节点的 handle 操作 → `-32006` + 可用 hint
5. `dry_run` 不产生任何副作用（对比执行前后 `scene.tree.get`）
6. 路径 `res://../../etc/passwd` → `-32008`
7. 批量第 3 个失败 → 前 2 个**仍然生效**、第 3 个返回错误：证明 batch 不是原子的，
   与 §2 边界表一致（这条是**负向**验收：如果哪天这里变成"全回滚"了，
   说明有人改了契约，文档要跟着改）
8. 审计日志有 7 条对应记录