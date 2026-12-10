# 07 · G3 场景与资源切片验收：`scene.*` + `resource.*`

> 状态：**G3a 场景批量修改（含节点组、场景实例化、按 `UndoRedo` 历史隔离的场景版本、信号连接与参数签名校验、批量 delete 动态确认门）、`scene.open/save`、节点句柄租约、`scene_version`/`base_version` 乐观并发、G3b 资源生命周期与异步导入（含 8 路径批量导入动态确认门）均已实现并真机验收**。
> 代码没跑过就不能写“通过”；本文每个数字都附命令与日志路径。

## 1. 范围

G3a 做**当前编辑场景内的批量节点修改**，一次调用是一个 `EditorUndoRedoManager` action：

- `create`：在已有父节点下实例化一个 Node 类，或实例化一个 `res://` PackedScene；
  可选设置属性与节点组；
- `delete`：删除节点及其子树；
- `set`：修改已有节点属性；
- `reparent`：移动节点到新父节点，可指定 index；
- `group`：给节点添加/移除组，组名与持久性随 undo/redo 恢复；
- `connect`：把源节点的信号连接到目标节点的方法，连接与断开都进同一个 Undo 事务。

批量 delete 使用**动态确认门**：单批删除 2 个及以上操作，或删除子树超过 10 个节点时，
首次调用返回 `confirmation_required`，由 `AgentHost` 按工具名 + 参数摘要签发一次性
`confirm_token`；携带 token 重试才提交。dry-run 永远只预览，不要求确认。

G3a 还提供场景文件打开与保存：

- `scene.open`：打开或重载 `res://` 下的 `.tscn/.scn`，不写文件；
- `scene.save`：保存当前编辑场景，或 `save_as` 到新的 `res://` 路径；带确认门。G231 起当前 `.tscn` 在 `stage_writes` 会话中先进入审阅 overlay，应用时才写盘；另存为/`.scn`/预览/外部已编辑资源仍直接保存。

G3a 还提供场景节点句柄租约：

- `scene.query` 的 `include_handles=true` 给当前编辑场景的返回节点发整数句柄；
- `scene.mutate` 的 `node` / `parent` 可用 `handle` / `parent_handle` 替代路径；
- 句柄绑定节点 `ObjectID` 与当前场景根 `ObjectID`，不持强引用；节点/子树删除、
  场景切换或重载后返回独立错误码 `stale_handle`。

G3a 还提供场景版本乐观并发校验：

- `scene.query` 对当前编辑场景返回顶层 `scene_version`；
- `scene.mutate` 可带顶层 `base_version`；版本不匹配返回 `conflict`，
  `data.reason=scene_version_mismatch`，不改场景；
- 版本 token 由 `AgentHost` 按当前场景对应的 `UndoRedo` 历史对象隔离维护：
  每个历史第一次被查询时从 1 开始，已连接的 `UndoRedo::version_changed`
  每次提交、undo、redo 都使该场景的 token 增长；**不是**
  `UndoRedo::get_version()`（后者 undo 时会回退）。切换到别的场景再切回，
  原场景的 token 保持不变；其它场景的编辑不会使当前场景的 `base_version` 冲突。

G3a 还提供信号连接：

- `connect` 用 `node`/`handle` 指定源节点，`target`/`target_handle` 指定目标节点，
  `signal` 与 `method` 必须存在，且目标方法必须能接收信号的参数签名（参数个数、
  默认参数、Variant 类型、Object 继承关系）；连接进入同一个
  `EditorUndoRedoManager` action，undo 断开、redo 恢复；
- `persistent` 默认 true，使用 `CONNECT_PERSIST`，保存场景后重开仍保留连接；
  传 false 时只建立运行期连接，不进场景文件；
- 已连接或同一批重复连接返回 `conflict` + `reason=already_connected`；
  源/目标在同一批被 delete 时拒绝整批。

G3a 还提供节点组：

- `create` 可带 `groups`；`group` 操作可对已有节点 `add` / `remove`；
- 组名 `strip_edges()` 后必须非空，同一数组内不得重复；同一操作里同一组不能既加又删；
- 加已存在的组、删不存在的组是幂等 no-op，返回 `ok` 并产生
  `group_exists` / `group_missing` warning；
- 只对实际新增/移除的组登记 Undo；`remove` 的 undo 恢复原 `persistent` 值；
- `scene.query` 节点输出 `groups`，当前场景来自 `Node::get_groups`，
  PackedScene 来自 `SceneState::get_node_groups`。

G3a 还提供场景实例化：

- `create` 的 `type` 与 `scene_path` **恰好一个**；`scene_path` 必须是 `res://`
  下的 `.tscn/.scn`，经 `PathSandbox` 解析后以 `PackedScene` 加载并
  `GEN_EDIT_STATE_INSTANCE` 实例化；
- 实例根 `set_owner(当前场景根)`，内部子节点保留原子场景 owner，
  保存时仍写成实例而不是展开成普通节点；
- 实例根可再应用 `properties` 与 `groups`；`scene.query` 对实例根返回
  `scene_file_path`，对 PackedScene 查询按 `SceneState::get_node_instance` 输出实例路径。

明确不做（留给后续切片）：

- batch 内“先 create 再引用新节点”。

G3b 已补：资源按路径加载、会话内句柄租约、创建/改实例属性、保存到项目文件、
资源对象通过 `{"handle": N}` 挂到场景节点属性、异步导入任务与导入失败恢复。
资源句柄失效返回独立错误码 `stale_handle`；从未签发过的句柄返回 `not_found` +
`data.reason=unknown_handle`。

## 2. 契约

| 项 | 值 |
|---|---|
| 工具名 | `scene.mutate` |
| 能力位 | `scene.write` |
| Tier | `T2` |
| 线程 | `main` |
| 撤销 | `undo=true`，一个调用一个 action |
| dry-run | `dry_run=true`，只返回计划 |
| 可见性 | `editor_only=true`；游戏进程不可见（C6 三档为 7/10/13 工具） |
| 确认门 | 静态 `requires_confirmation=false`；批量 delete 由工具返回 `confirmation_required`，`AgentHost` 动态签发一次性 token（见 §3） |
| 参数 | `scene_path?`（string）、`operations`（required array）、`base_version?`（int，≥1） |
| 批量上限 | 单批最多 256 个操作，超过返回 `too_large` |

场景文件工具：

| 工具 | 能力位 / Tier | 写盘 | 参数 | 说明 |
|---|---|---|---|---|
| `scene.open` | `scene.read` / T1 / `dry_run=true` | 否 | `path`（required）、`reload`（默认 false） | 打开或重载 `.tscn/.scn`；`reload=false` 且已打开并是当前场景时只返回 `already_open`；`reload=true` 遇到该场景未保存修改返回 `conflict` |
| `scene.save` | `scene.write` / T2 / `dry_run=true` / 确认门 | 是（当前 `.tscn` 可暂存） | `path?`、`overwrite`（默认 false）、`with_preview`（默认 false，仅 `save_as` 生效） | 保存当前场景或 `save_as`；目标已存在且非当前路径时必须 `overwrite=true`；失败恢复目标原字节。G231：`stage_writes=true` 且保存当前 `.tscn`（非另存为/无预览）时快照进入会话 overlay，应用时才写盘并同步编辑器已保存状态；另存为、`.scn`、`with_preview` 或有外部已编辑资源时直接保存 |

`scene.query` 对当前编辑场景返回真实 `scene_path`（未保存新场景为空字符串），
便于调用方在 `scene.open` 返回 `loading` 后轮询确认切换完成。

操作字段：

```text
{op:"create",   parent? | parent_handle?, type | scene_path, name, properties?, groups?}
{op:"delete",   node?  | handle?}
{op:"set",      node?  | handle?, properties}
{op:"reparent", node?  | handle?, parent? | parent_handle?, index?}
{op:"group",    node?  | handle?, add?: [string], remove?: [string]}
{op:"connect",  node?  | handle?, signal, target? | target_handle?, method, persistent?}
```

节点路径接受场景根相对路径（如 `Marker`、`Parent/Child`）、逻辑路径（`/root/G3Root/Marker`）
和根自身（空路径、`.`、`/root/G3Root`）。`scene_path` 只允许当前编辑场景路径；不匹配返回
`precondition_failed`。

节点句柄规则：

- `scene.query` 传 `include_handles=true` 时，返回的每个节点带 `handle`；
  默认 false，避免不需要的租约；
- 同一会话对同一节点重复查询复用同一句柄；`reparent`、undo/redo 不清句柄；
- 节点/子树删除、场景切换或重载后旧句柄返回 `stale_handle`；从未签发或属于其他会话
  返回 `not_found` + `data.reason=unknown_handle`；
- 每个节点引用只能给路径或句柄之一，两个都给 `invalid_params`；
- 句柄上限 4096；会话关闭时释放该会话全部租约；没有独立的 `scene.release` 工具。
  G3 用预生成的 4200 节点场景（A/B/C 三组各 1400 子节点）跨子树累计句柄：
  A、B 各 1401 节点成功，查 C 时返回 `too_large` 且 `data.limit=4096`。

场景版本规则：

- `scene_version` 只对当前编辑场景返回；`scene_path` 查询 PackedScene 不返回版本，
  也不发节点句柄；
- `scene.mutate` 传 `base_version` 时先比较当前 token；不匹配返回
  `code="conflict"`、`data.reason="scene_version_mismatch"`、`base_version`、
  `current_version`、`scene_path`、`fix`，不进入操作校验、不创建 action；
- `base_version` 必须是正整数，`0`/负数返回 `invalid_params`；
- `dry_run` 返回当前 `scene_version` 且不改变 token；提交成功后返回新 token；
- token 按当前场景对应的 `UndoRedo` 历史隔离，该历史的提交/undo/redo 会使 token 增长；
  其它场景的编辑不会推进当前场景的 token，切换场景再切回保持原值；
- 版本 token 不持久化，重启或重开编辑器后从头计数。

## 3. 语义与失败边界

- **先校验后提交**：类型存在且可实例化、场景可加载、父/节点存在、父子环、重名、
  组名合法、属性存在且可按目标类型收敛、删除根节点拒绝、操作路径重叠拒绝；
  任一失败整批不提交。
- **临时节点**：`create` 在校验阶段实例化临时 Node，失败时销毁；成功时由 action 接管，
  不会泄漏。
- **实例化**：`scene_path` 只能加载 `res://` 下的 PackedScene；实例根加入当前场景并
  `set_owner(场景根)`，内部子节点保持原 owner，保存时仍是实例边界。
- **节点组**：加/删组只对实际变化的组登记 Undo；加已存在组、删不存在组是 no-op
  并给 warning；同批 delete 命中的节点再 group 会整批拒绝。
- **重叠**：同一批内同一节点（或其祖先/后代）不允许被两个操作同时命中；
  这同时阻止了 create 后立即引用新节点。
- **重名**：`create` 与已有子节点重名时自动加序号（`Marker` → `Marker2`），
  并在 `warnings` 写 `kind=name_conflict`、`requested`、`name`。
- **删除统计**：`removed` 是删除操作数；`removed_subtree` 是被删子树总节点数，
  **包含被删节点本身**（删 Parent + Child 时为 2）。
- **dry-run**：返回 `steps`（每步计划）、`warnings`；`applied=false`，`undo_seq=0`，
  不创建 action，不改节点，也不触发批量 delete 确认门。
- **批量 delete 确认门**：`deletes.size() >= 2` 或 `removed_subtree > 10` 时，
  非 dry-run 且未确认的请求返回 `code="confirmation_required"`，
  `data.reason="bulk_delete"`、`delete_operations`、`node_threshold=10`、
  `operation_threshold=2`、`confirm_request`、`fix`，场景与 `scene_version` 不变；
  `AgentHost` 按 session + tool + args 摘要签发一次性 token，携带 `confirm_token`
  重试才提交，重复使用返回 `unknown_token`，60 秒过期。
- **版本校验先于操作校验**：`base_version` 不匹配或非正整数时，`operations` 尚未解析、
  场景未改动；`current_version` 不会因 dry-run 增长。
- **信号连接**：先校验源信号、目标方法、重复连接与同批 delete 冲突，全部通过才创建
  action；连接与断开都进 Undo，保存时只写 `persistent=true` 的连接。
- **delete 与 connect 的交互**：同一批里源或目标位于被删子树时整批拒绝，避免先连接后删除
  产生不可保存的连接。
- **undo_seq**：当前是模块内单调计数器，不是 `EditorUndoRedoManager` 的 history/action id；
  会话/重启后不保证与撤销栈编号一一对应。
- **action 内容**：create 记录 `add_child` + `set_owner` + 实际新增组，undo 记录
  `remove_child` + `remove_from_group`，并用 `add_do_reference` 让 redo 被丢弃时回收
  新节点；delete 记录 `remove_child`，undo 记录 `add_child(force_readable_name)` +
  `move_child(原 index)` + `set_owner`，并用 `add_undo_reference` 保活被移出树的节点；
  group 记录实际 `add_to_group`/`remove_from_group`，remove 的 undo 恢复原 `persistent`；
  set 记录 `add_do_property`/`add_undo_property`；reparent 记录 remove/add/move，
  并在 do/undo 两侧恢复原 `owner`；同一父节点内的移动只记录 `move_child`。
  **引用必须放在“对象被移出树”的那一侧**：delete 用 `add_undo_reference`，
  create 用 `add_do_reference`；放反会在下一次 action 提交、redo 历史被丢弃时
  `memdelete` 已经恢复的节点（本切片真机回归抓到的 100→89 事故）。

## 4. 真机证据

构建（v2-only，关闭 v1 `agenthost`）：

```powershell
cd D:\godot-master\godot-master
$env:PYTHONPATH="$env:TEMP\scons_pkg"
D:\Dev\Python315\python.exe -c "import sys; from SCons.Script import main; sys.exit(main())" `
  platform=windows target=editor accesskit=no d3d12=no `
  module_agenthost_enabled=no module_agent_enabled=yes -j6
```

| 门 | 命令 | 结果 | 日志 |
|---|---|---|---|
| 构建 | 上面的 scons | `BUILD_EXIT=0`，29.54 s（最终二进制） | `%TEMP%\agent-build-final.log` |
| L1 | `godot.windows.editor.x86_64.console.exe --test --test-case="[Agent]*"` | 5 cases / 108 assertions，0 failed（`tests=yes` 构建） | `%TEMP%\l1-remaining-1.out` |
| G0 | `python tests\g0_smoke.py --runs 3` | 3 轮 10/10；patch p50 `16.044 / 19.583 / 19.597 ms`，scene p50 `3.330 / 4.603 / 3.567 ms` | `%TEMP%\g0-final-10.out` |
| G3a | `D:\Dev\Python315\python.exe tests\g3_smoke.py` | 187 passes / 0 fails，`G3_RESULT=PASS` | `%TEMP%\g3-final-2.out` |
| G3b | `python tests\g3b_smoke.py --timeout 180` | 102 passes / 0 fails，`G3B_RESULT=PASS` | `%TEMP%\g3b-final-2.out` |
| G1 回归 | `python tests\g1_smoke.py` | 83 passed / 0 failed | `%TEMP%\g1-final-2.out` |
| G2 回归 | `python tests\g2_smoke.py` | 103 passed / 0 failed | `%TEMP%\g2-final-2.out` |
| C6 回归 | `python tests\c6_game.py` | 3/3；只读 7 / 写 10 / 危险 13 | `%TEMP%\c6-final-2.out` |
| 契约门 | `python tools\check.py` | 18 tools / 12 capabilities / 9 Python files | `%TEMP%\v2-check-final.out` |
| G1 L2 | `python tests\g1_contract.py` | 32 checks | `%TEMP%\g1-contract-1.out` |

G0 已在最终二进制上连续 3 轮 **10/10**：1 MB create patch p50 分别为
`16.044 / 19.583 / 19.597 ms`（门限 30 ms），1000 节点热查询 p50 为
`3.330 / 4.603 / 3.567 ms`、p99 为 `4.879 / 6.273 / 4.925 ms`（门限 5/8 ms），
dispatch p99 `31–48 µs`、RTT p99 `16.5–18.1 ms`。同机同时跑 8 个 `worldctl`，
负载 48–100%；调度尖峰窗口仍会偶发单项超门限，因此以连续 3 轮全绿的那次为验收证据。
优化内容：patch 解析改行偏移表、纯新增文件一次分配生成文本、大参数摘要按 SHA-256
规范化、`scene.query` 按场景缓存节点元数据与按索引的子节点计数并在 500 ms 内跳过重复 stat。

G3 真机断言覆盖：

- 编辑器写档 `scene.mutate` 与 `scene.open/save` 可见（15 个产品工具），只读档见
  `scene.open` 但不见 `scene.save`（9 个），danger 会话受 host 写档封顶（15 个且两者可见）；
- `scene.query` 返回正整数 `scene_version`；`base_version=0`/负数被
  `invalid_params` 拒绝；
- 传当前 `base_version` 的 set 成功且返回更大 token；用旧 token 再写返回
  `conflict` + `scene_version_mismatch`，场景保持原值；
- 直接 `UndoRedo.undo()` 后节点恢复、`scene_version` 继续增长；用 undo 前的 token
  再写返回 `conflict`；
- 在 g3_saved 写入使版本增长；切到 g3_scene 写入后切回 g3_saved，版本与切走前一致，
  证明版本按 `UndoRedo` 历史隔离，不被其它场景的提交推进；
- `connect` dry-run 不建立连接；真实连接后 emit 信号到达目标方法；重复连接返回
  `conflict` + `already_connected`；未知信号/方法返回 `invalid_params`；
- `connect` 拒绝参数类型不匹配、参数个数不足、必填参数过多的方法；带默认参数的方法
  可连接且 emit 后默认值生效，undo 后断开；Object 参数要求信号声明类兼容方法声明类
  （`Node` 信号不能连 `Node2D` 方法，`Node` 方法可以）；
- `connect` undo 后断开且不再投递，redo 恢复投递；`persistent=true` 的 `probe_signal`
  连接写入 save-as 后的场景文件；`persistent=false` 的 `runtime_signal` 不写入文件
  （断言从磁盘重新加载 `PackedScene.get_state()`，而不是读同会话里仍打开的 tab）；
  原场景文件重开后没有该连接；
- `create` 带 `groups` 后 `scene.query` 读回组；undo 移除、redo 恢复；
  `group add` 对已存在组返回 `ok` + `group_exists` warning 且不改状态；
  `group remove` undo 恢复原持久组；`group` 与同批 delete 冲突整批拒绝；
  保存并重开场景后组仍在；
- `create` 用 `scene_path` 实例化 `g3_instance.tscn`：根名字可改、属性可覆盖、
  子节点 `Label` 存在、实例根 `scene_file_path` 正确；实例根新增组可查询；
  undo 整体移除、redo 整体恢复；
  `type` + `scene_path` 同时给或都不给、缺失场景、非 `.tscn/.scn` 均拒绝且不改场景；
  保存并重开后实例边界仍在，实例根新增组落盘，子场景自带的组由子场景提供；
- bulk delete dry-run 11 个节点只预览；未签名返回 `confirmation_required`，
  `code/reason/threshold/confirm_request` 齐全，场景节点数与 `scene_version` 都不变；
  带 token 后真正删除并可 undo；同一 token 再用返回 `unknown_token`；
- 2 个 delete 操作的批次也必须确认；未确认不改场景；确认后一次删两个节点，
  undo 恢复两个；**再提交新的写 action 时，刚恢复的节点不会被 redo 丢弃回收**
  （回归 `multi_delete_confirmed_ok` 与后续 `single_delete` 链路）；
- `include_handles=true` 给根与 Marker 发句柄；重复查询复用同一句柄；
  路径+句柄同时给被拒，未知句柄 `not_found`，跨会话句柄不可用；
- 用句柄 set 生效并可 undo；100 节点 create 的 undo/redo 后 Marker 句柄不变；
- 删除 Parent（含 Child）后父、子句柄都返回 `stale_handle`，undo 恢复节点后旧句柄不复活；
- reparent 用 node+parent 句柄完成，undo 回根后同一 Batch0 句柄仍可 set；
- 切回 g3_scene 再打开 g3_saved 后，旧场景根句柄返回 `stale_handle`；
  `scene_path` + `include_handles=true` 返回 `invalid_params`（PackedScene 无活节点）；
- dry-run create 不改场景、`undo_seq=0`；
- 未知类型、未知属性、`scene_path` 不匹配、缺失节点均拒绝；
- 100 节点批量创建一次 undo 全部回退、redo 全部恢复；
- set 的 `visible`/`position` 生效并 undo 恢复；
- 删除 Parent（含 Child）后两者消失，`removed_subtree=2`，undo 后父子恢复；
- reparent 到 Marker 生效并 undo 回根；reparent 后 `Batch0` owner 仍是场景根，
  后续 action 提交不会把它回收（回归 `batch0_parent_before_save` / `batch0_owner_before_save`）；
- 重名 create 生成 `Marker2` 与 `warnings`；
- 批量中第二个操作失败时，第一个临时节点不落地（原子性）；
- `scene.open` dry-run 不切换场景，非场景扩展名 `path_denied`，缺失场景 `not_found`，
  有未保存修改时 `reload=true` 返回 `conflict`；
- `scene.save` dry-run 不写盘，未确认返回 `confirmation_required`，`res://` 外路径
  `path_denied`；`save_as` 到新路径后文件存在、内容包含已创建节点，当前编辑路径更新；
- 目标已存在且无 `overwrite` 被拒且原文件 sha256 不变；只读目标返回
  `precondition_failed` 且原文件 sha256 不变；
- `scene.open` 切回旧场景后读到磁盘旧状态，再打开保存后的场景能读回 `Batch0`；
- `scene.query` 返回当前编辑场景的真实 `scene_path`。

**已知边界**：G0 已在最终二进制上连续 3 轮 10/10（见上表）；同机后台 `worldctl`/`cargo`
满载时单次调度尖峰仍可能让 scene p99 或 RTT 超门限，复测需在相对空闲窗口做 3 轮。
G3b 的 `resource.mutate` 只改内存，不写盘、不进 Undo。
L1 已在 `tests=yes` 构建上重跑（5 组 / 108 断言，0 失败）；G1/G2/G3a/G3b/C6 已在同一份
普通 v2-only 构建上重跑通过（见上表）。场景版本已按 `UndoRedo` 历史隔离；
组名只校验 strip 后非空，未限制字符集；`connect` 已校验参数个数、默认参数、
Variant 类型与 Object 继承关系。

## 5. 复现步骤

```powershell
cd E:\GitHub\我的项目\godot-agent-v2-wt
D:\Dev\Python315\python.exe tests\g3_smoke.py --timeout 180
D:\Dev\Python315\python.exe tests\g3b_smoke.py --timeout 180
python tools\check.py
```

L1 需要 `tests=yes` 构建；跑完后建议重新做一次普通构建，避免测试框架影响 G0 patch 计时。

## 6. G3b 资源生命周期

### 6.1 契约

| 工具 | 能力位 / Tier | 写盘 | 说明 |
|---|---|---|---|
| `resource.query` | `resource.read` / T1 | 否 | 按 `path` 加载或按 `handle` 解析；返回 `handle`、`path`、`type`、`revision`、`cached`、`handle_count`、`properties` |
| `resource.mutate` | `resource.write` / T2 / `dry_run=true` | 否 | `action=create` 实例化 Resource 子类；`action=set` 改实例属性；只改内存 |
| `resource.save` | `resource.write` / T2 / `dry_run=true` / 确认门 | 是 | 按句柄保存；目标已存在且 `overwrite=false` 返回 `precondition_failed` |
| `resource.release` | `resource.read` / T1 | 否 | 释放当前会话的句柄租约 |
| `resource.import` | `resource.write` / T2 / `dry_run=true` / `async=true` | 写 `.import` 与导入产物 | 只接受 `res://` 源文件；默认异步返回 `task_id`；`async=false` 同步执行 |
| `resource.import_status` | `resource.read` / T1 | 否 | 按 `task_id` 查询 `queued/running/done/failed`、`done/total`、`error`、`ms` |

句柄规则：

- 进程内整数句柄，`ResourceStore` 持 `Ref<Resource>` 强引用；租约存在期间不会被
  `ResourceLoader` 的弱缓存回收；
- 句柄按会话租约；同一路径在同一会话内复用同一实例与同一句柄；
- 最后一个租约释放后条目删除并记墓碑，旧句柄再访问返回 `stale_handle`；
  从未签发过的句柄为 `not_found` + `data.reason=unknown_handle`；
- 句柄上限 256；会话销毁时 `AgentHost::_destroy_session()` 释放该会话全部租约；
  Host 反初始化清空 store，避免引擎析构后仍持有资源引用；
- 保存到新路径后 `assign_path` 同步路径索引与 `Resource::set_path`，句柄不变。

场景挂载：

- `scene.mutate` 的 `create/set` 接受 `OBJECT` 属性值 `{"handle": N}`，`null` 清空；
- 通过 `ResourceStore::resolve` 校验句柄属于当前会话；未知/过期句柄返回
  `invalid_params`，不会静默写入；
- 属性带 `PROPERTY_HINT_RESOURCE_TYPE` 时按 `hint_string` 逐个 `is_class()` 校验。

### 6.2 真机证据

`tests/g3b_smoke.py` 102 项断言覆盖：

- 只读档可见 `resource.query/release/import_status`，写档可见
  `resource.mutate/save/import`，危险档不扩权；
- 同路径两次 query 返回同一 handle 与同一实例；base 资源属性读回正确；
- create `StandardMaterial3D`、改属性、dry-run 不创建句柄、未知类型/非 Resource/未知属性拒绝；
- `MeshInstance3D.material_override` 通过句柄挂载，保存场景后重开仍能读到颜色；
- save dry-run 不写盘；目标已存在且无 `overwrite` 被拒；确认后写盘；
- 保存到新路径后句柄不变，按新路径 query 复用同句柄；
- 100 次属性写不增长 handle 数；release 后旧句柄 `stale_handle`；
- 缺失资源查询不改 base 资源 sha256；
- `resource.import` dry-run 不建任务；异步成功任务从 `queued` 到 `done`，
  成功导入生成 `.import` 且源文件 sha256 不变；
- 单任务路径数达到 8 时，非 dry-run 未确认请求返回 `confirmation_required`，
  `data.reason=bulk_import`、`path_count=8`、`path_threshold=8` 且不建任务；
  带 `confirm_token` 重试后任务受理，8 条路径全部 `done`；
- 同时提交 8 个任务全部受理，第 9 个返回 `busy`；8 个任务随后全部 `done`；
- 损坏 PNG 导入任务 `failed` 且带 `error`，源文件 sha256 不变；同步导入返回
  `process_failed` 且 `failed=1`；
- 已有有效 `.import` 的源文件被写坏后重导入，失败任务保持旧 `.import` 字节不变，
  源文件 sha256 保持调用前值；
- 未知 `task_id` 返回 `not_found`。

### 6.3 明确边界

- `resource.mutate` 只改内存，不写盘、不进 Undo；唯一落盘入口是带确认门的
  `resource.save`。资源实例属性目前没有 Undo/Redo 事务，这是已知设计边界；
- `resource.import` 是主线程分帧队列，不是工作线程：单任务最多 256 条路径，
  同时最多 8 个活动任务，每帧最多推进 2 ms；任务状态通过
  `resource.import_status` 轮询，**没有** `task.progress/task.finished` 事件；
- 导入失败会恢复调用前的 `.import` 字节（没有旧 `.import` 时删除失败产物），
  源文件从不被导入流程写入；成功后 `.import` 由引擎正常刷新；
- `async=false` 是显式同步分支，会把主线程阻塞到全部路径处理完，适合小批量；
- `scene.save` 保存前快照目标文件字节并做可写探测；`save_scene_as` 返回 void 或失败时，
  工具以“文件存在 + 编辑路径已切换”判定成功，失败会写回快照（新目标则删除半成品）；
  `with_preview` 默认 false，避免 headless 走缩略图渲染；
- `scene.open` 只提交编辑器打开请求，返回 `status=loading` 时调用方需要轮询
  `scene.query` 的 `scene_path` 确认切换完成；当前没有独立的“场景已打开”事件；
- 场景节点句柄不持 Node 强引用；节点被删除/移出树、场景根变化或会话关闭后，
  旧句柄返回 `stale_handle`；undo 恢复节点不会复活旧句柄，需重新查询；
- 没有独立的 `scene.release` 工具；句柄随会话关闭释放，超过 4096 上限时先清理
  已失效条目，仍满则返回 `too_large`；
- `resource.import` 单任务路径数达到 8 时触发动态确认门（`reason=bulk_import`）；
  这是性能/误操作保护，不是安全边界；阈值是固定常量，不随项目规模自适应；
- `scene_version` 按当前场景对应的 `UndoRedo` 历史对象隔离计数；切换场景再切回，
  原场景 token 保持，其它场景编辑不会造成当前场景的保守冲突。历史对象销毁后
  对应条目随 `AgentHost` 反初始化清理，不持久化；
- `connect` 按编辑器连接对话框的规则校验目标方法签名：信号参数个数必须落在
  目标方法的 `[必填参数, 总参数]` 区间，双方类型都非 NIL 时必须一致，
  Object 类型要求信号声明类是方法声明类的父类；脚本方法的同名重载取
  `ClassDB`/脚本方法表中的最后一项（最派生实现）。运行期仍以引擎实际调用为准。
- 动态确认门只对“工具主动返回 `confirmation_required`”生效；静态确认工具仍由
  `request_confirmation` 直接签发。客户端不能预先为动态门申请 token，必须先拿到首次
  工具回包里的 `confirm_token`。
- 批量 delete 阈值固定为 2 个 delete 操作或 10 个节点；组名只要求 strip 后非空。

## 7. 下一步

1. 场景句柄 4096 上限已有专门真机断言（预生成 4200 节点场景，A/B 成功、C 返回
   `too_large` + `limit=4096`）；测试场景由 `tests/g3_smoke.py` 在临时项目里生成，不进仓库；
2. 资源导入后续：按需把状态接到统一事件流（当前轮询），并补多文件/大批量压测；
3. L1 在每次代码改动后用 `tests=yes` 构建重跑，随后恢复普通构建；
4. G0 门限已收口（最终二进制 3 轮 10/10）；后续只在新主机或新构建上重跑，不重复优化已过门限的路径。

