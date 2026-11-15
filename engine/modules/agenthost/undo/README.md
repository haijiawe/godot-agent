<!--
dir
purpose: UndoTransaction：包装 EditorUndoRedoManager，实现逆操作表
owner: engine
layer: 2
depends: [handle, metrics]
forbidden: [io, protocol]
-->
# engine/modules/agenthost/undo/ — 撤销事务

一句话：**把"一次 agent 工具调用"翻译成"一次人能按 Ctrl+Z 撤销的动作"**。

```
工具实现      undo/           引擎
  |             |              |
  begin ------> UndoTransaction ---> EditorUndoRedoManager::create_action
  add_call ---> （暂存，不登记）
  add_call ---> （暂存，不登记）
  commit -----> 一次性 flush -------> add_do_methodp / add_undo_methodp
                |                    add_do_reference / ...
                +-------------------> commit_action(execute)
```

中间那层"暂存"不是多余设计，理由见下面《为什么登记要延迟》。

## 文件

| 文件 | 作用 |
|---|---|
| `undo_seam.h` | 对 `dispatch/` 的唯一接口（纯虚 `UndoService` + 工厂）。**不含任何编辑器头**，所以 dispatch 不需要 `#ifdef TOOLS_ENABLED`。 |
| `undo_transaction.h/.cpp` | 真正的事务对象，`#ifdef TOOLS_ENABLED` 全包围。 |
| `dry_run.h/.cpp` | 干跑计划（只记录不执行），不依赖编辑器，两种构建都在。 |
| `undo_service.h/.cpp` | 两个实现：`EditorUndoService`（编辑器）与 `NullUndoService`（模板/无撤销栈）。 |

`forbidden: [io, protocol]` 的意思：这一层不许 include 传输层和协议生成物的头。
错误码到 JSON-RPC 的映射在 `dispatch/` 做，这里只返回 `Error` + 中文说明。

## 为什么登记要延迟（staging）

朴素做法是 `create_action` 之后直接 `add_do_method`，出了问题再想办法撤。
问题是：**一旦第一次 `add_*` 发生，引擎就为这次 action 建立了 history 并进了栈**
（`editor_undo_redo_manager.cpp:117-120`，`get_history_for_object` 惰性建 action）。
这时候如果工具的第三个参数校验失败，栈里已经躺着一个半截 action。

所以这里把 `add_*` 全部暂存进 `Vector<StagedOp>`，`commit()` 时才：

1. 先整批 `_resolve()`：把所有 `ObjectID` 换成 `Object*` 并检查是否还活着。
2. 全部通过才逐条 flush 给 `EditorUndoRedoManager`。
3. 最后 `commit_action(p_execute)`。

任何一个环节失败都走 `abort()`，只清本地数组——因为**引擎侧没被碰过**。
依据是 `commit_action` 在 `pending_action.history_id == INVALID_HISTORY` 时直接
`return`（`editor_undo_redo_manager.cpp:246-249`，注释原文 "Empty action, do nothing"），
而 `create_action` 在没指定 history 时只记名字（`:130-147`）。所以"开了又弃"零残留。

## 哪些操作必须进事务

**任何改变场景内容、且用户会期望 Ctrl+Z 能回退的操作**，一条不漏：

| 操作 | do 登记 | undo 登记 |
|---|---|---|
| 新建节点 | `add_child` + `set_owner` | `remove_child`（`remove_child` 后节点仍被本地引用持有，再由 `add_undo_reference` 交给撤销栈） |
| 删除节点 | `remove_child` | `add_child` + `set_owner` + 恢复 `index`，**必须 `add_undo_reference`** |
| 改属性 | `set(name, new)` | `set(name, old)` |
| 换父节点 | `reparent(new_parent)` | `reparent(old_parent)` + 恢复 `index` |
| 连接信号 | `connect` | `disconnect` |
| 复制子树 | 逐个 `add_child` + `set_owner` | 逐个 `remove_child` |

删除节点那条要特别注意：`add_undo_reference` 的语义是**所有权移交给撤销栈**。
非 RefCounted 对象在 `Operation::delete_reference()` 里是直接 `memdelete`
（`core/object/undo_redo.cpp:39-49`）。少了这一行，节点脱离树后引用计数归零，
撤销时就是 use-after-free，而不是"撤销失败"。编辑器自己在
`editor/docks/scene_tree_dock.cpp:602/:3038/:3479/:4810/:4893` 全都是这个写法。

### 登记顺序 = 执行顺序（这一点容易搞反）

`UndoRedo::_process_operation_list()` 是**正向遍历**链表
（`core/object/undo_redo.cpp:346-352`，`for (; r_elements; r_elements = r_elements->next())`），
`undo()` 只是把链表头换成 `undo_ops.front()`（`:433`）。
所以 **undo 操作按你登记的顺序执行，不是倒序**。

由此得出两条写工具的硬规矩：

- 删除节点的 undo 必须按 `add_child` → `set_owner` → `move_child` 的顺序登记。
  反了就会在节点还没进树的时候设 owner 或移动位置，静默失效。
- 一次事务里有多步相互依赖的操作时，do 与 undo 两个列表都要各自排好，
  不要指望"引擎会帮我倒着撤"。

顺带一句：`add_*_methodp` 内部是 `Callable(p_object, p_method).bindp(p_args, p_argcount)`，
参数在登记时就绑好了，执行时 `callp(nullptr, 0, ret, ce)` 不带参数
（`core/object/undo_redo.cpp:365`）。所以参数对象在事务存续期间必须一直活着——
这也正是 `add_*_reference` 存在的原因。

## 哪些操作刻意不进事务

这些能力和 `undo` 无关，**登记进去反而是破坏**：

| 操作 | 为什么不做 |
|---|---|
| 切换主屏幕 / 工作面 | 属于"视图"，不是"内容"。进了栈，用户按 Ctrl+Z 会莫名其妙跳面板。 |
| 移动 3D/2D 相机、聚焦选择 | 同上。相机位置是视野，不是场景数据。 |
| 选中/取消选中节点 | 选择是瞬时状态；撤销栈里塞选择变更会让"撤销"变成"回放我的鼠标"。 |
| 打开/关闭场景文件 | 这是文档级操作，走 `editor.scene.open`，由引擎自己的对话框与提示负责。 |
| 悬停、拖拽预览、鼠标移动 | T3 输入注入层的东西，本身无持久副作用。 |
| 纯读取工具（`scene.tree.get` 等） | 没有副作用，没有可撤销的东西。 |

判据只有一句：**如果用户看不到"场景/资源的内容"发生变化，就不要进撤销栈。**
`docs/14-ux-operations.md` 对此有完整的三层机制讨论（命令层 / 状态层 / 输入注入层）。

## 干跑（dry_run）

`begin_dry_run(name)` 之后，`add_call` / `add_property` / `add_reference` **全部改路由**
到 `DryRunPlan`，`commit()` 返回计划而绝不执行、绝不登记。这样工具实现里同一串
登记代码有两条落点，**计划与真实执行不可能漂移**——这是干跑可信的唯一保证。

计划结构（`DryRunPlan::take`）：

```json
{
  "dry_run": true,
  "action_name": "创建 Node3D",
  "steps": [
    {"op":"create_node","side":"do","target":"/root/Main","method":"add_child","args":["Node3D#12345(游离)"]},
    {"op":"set_owner","side":"do","target":"Node3D#12345(游离)","method":"set_owner","args":["/root/Main"]},
    {"op":"set_properties","side":"do","target":"/root/Main/Player","property":"position","value":[0,0,0]}
  ],
  "step_count": 3,
  "undo_available": true
}
```

为什么这样设计能让 agent 判断"要不要真的做"：

- `steps` 是**有序的**，agent 能读到执行顺序（先 add_child 再 set_owner，顺序反了 owner 失效）。
- 每条都有 `target`，而且是**人能看懂的场景路径**（游离节点退回 `类名#实例号(游离)`）。
  拿不到路径说明对象还没进树，agent 因此能发现"我要设属性的那个节点其实不在场景里"。
- `side` 区分 do/undo。agent 能提前看到"撤销会怎么撤"，从而判断这笔操作是否可逆。
- `undo_available: false` 就是明确告知"你做了之后无法 Ctrl+Z"，而不是让 agent 自己猜。
- 干跑**零副作用**：不建 action、不执行、不改属性。这一点是 M3 验收第 5 条。

## 已知限制

1. **只能操作当前编辑场景**。同一个 action 跨不同 history 会让引擎报
   "UndoRedo history mismatch"（`editor_undo_redo_manager.cpp:111`，
   `ERR_FAIL_COND_V_MSG`）。所以工具必须只作用在 `EditorInterface::get_edited_scene_root()` 之下。
2. **必须有打开的场景**。`begin()` 在 `get_edited_scene_root()` 为空时直接失败，
   不做静默成功——静默成功会让 agent 以为写进去了，实际什么都没发生。
3. **模板构建没有撤销栈**。`NullUndoService` 会把所有写操作回 `ERR_UNAVAILABLE`，
   由 `dispatch/` 映射成 `-32011 precondition_failed`。M0–M4 只支持编辑器模式。
4. **不要在事务开着的时候调用 `undo()`**。会回 `ERR_BUSY`，因为那等于在引擎提交动作
   的中途改栈。同理 `begin()` 在已有事务开着或干跑中时失败。

## 线程

全部主线程。每个会碰引擎对象的入口都用 `Thread::is_main_thread()` 断言前置，
因为 `EditorUndoRedoManager`、`Node`、`Object` 都不是线程安全的。
不主动起 Thread；如果将来 M4 把 IO 移到副线程，调用必须经
`MessageQueue::push_callablep` 回到主线程再进这一层。

## 验证方式

不跑 `scons`（会和其他并行工作打架），用独立翻译单元编译。下面用两个占位符，
具体绝对路径见 `docs/09-build-and-verify.md`（本文档所在的目录树禁写绝对路径，
挪动工作区就会失效）：

- `$GODOT` = 引擎源码根
- `$VCVARS` = `vcvars64.bat` 所在位置（`<VS 安装根>\VC\Auxiliary\Build\vcvars64.bat`）

```powershell
cmd /c "call `"$VCVARS`" >nul 2>&1 && set" | ForEach-Object {
  if ($_ -match '^([^=]+)=(.*)$') { Set-Item -Path ("env:"+$matches[1]) -Value $matches[2] -ErrorAction SilentlyContinue }
}
$inc  = @('/I',$GODOT,'/I',"$GODOT\modules",'/I',"$GODOT\modules\agenthost",'/I',"$GODOT\platform\windows")
$defs = @('/DWINDOWS_ENABLED','/DWASAPI_ENABLED','/DWINMIDI_ENABLED','/DTYPED_METHOD_BIND',
          '/DWIN32','/DWINVER=0x0A00','/D_WIN32_WINNT=0x0A00','/DNOMINMAX','/D_WIN64')
$flags = @('/c','/nologo','/std:c++17','/Zc:__cplusplus','/EHsc','/utf-8','/bigobj','/W3')
cl @flags @inc @defs '/DTOOLS_ENABLED' '/DDEBUG_ENABLED' undo_service.cpp
```

`$GODOT` 与 `/I "$GODOT\platform\windows"` 都不能省：缺后者时 `core/typedefs.h` 会报
`fatal error C1083: 无法打开包括文件: "platform_config.h"`。`$defs` 抄自
`platform/windows/detect.py:393-406`。

两个配置都要过：带 `/DTOOLS_ENABLED`（编辑器）与不带（模板）。`/utf-8` 不能省——
本机代码页是 GBK，源码里的中文会让 MSVC 按 GBK 解释并吞掉引号。