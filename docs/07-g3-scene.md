# 07 · G3a 场景切片验收：`scene.mutate` 与 Undo/Redo

> 状态：**G3a 已实现并真机验收**。G3 只完成“场景批量修改”这一半；
> 资源生命周期、场景 open/save、句柄租约仍是 G3b。资源域没有通过项，不能把本文当成 G3 全绿。
> 代码没跑过就不能写“通过”；本文每个数字都附命令与日志路径。

## 1. 范围

G3a 只做**当前编辑场景内的批量节点修改**，一次调用是一个 `EditorUndoRedoManager` action：

- `create`：在已有父节点下实例化一个 Node 类，设置属性；
- `delete`：删除节点及其子树；
- `set`：修改已有节点属性；
- `reparent`：移动节点到新父节点，可指定 index。

明确不做（留给 G3b 及后续）：

- `base_version` 乐观并发校验；
- `signal_connect`、组、场景实例化、保存；
- 场景句柄租约与 `stale_handle`；
- 资源创建/加载/属性/挂载/导入/保存；
- batch 内“先 create 再引用新节点”；
- 资源对象作为属性值（`Object` 目前只接受 null，避免无句柄的裸指针跨层）。

## 2. 契约

| 项 | 值 |
|---|---|
| 工具名 | `scene.mutate` |
| 能力位 | `scene.write` |
| Tier | `T2` |
| 线程 | `main` |
| 撤销 | `undo=true`，一个调用一个 action |
| dry-run | `dry_run=true`，只返回计划 |
| 可见性 | `editor_only=true`；游戏进程不可见（C6 三档仍为 5/6/9 工具） |
| 确认门 | 当前 `requires_confirmation=false`；靠 UndoRedo 回退，是否对批量 delete 加确认门未拍板 |
| 参数 | `scene_path?`（string）、`operations`（required array） |
| 批量上限 | 单批最多 256 个操作，超过返回 `too_large` |

操作字段：

```text
{op:"create",   parent, type, name, properties?}
{op:"delete",   node}
{op:"set",      node, properties}
{op:"reparent", node, parent, index?}
```

节点路径接受场景根相对路径（如 `Marker`、`Parent/Child`）、逻辑路径（`/root/G3Root/Marker`）
和根自身（空路径、`.`、`/root/G3Root`）。`scene_path` 只允许当前编辑场景路径；不匹配返回
`precondition_failed`。

## 3. 语义与失败边界

- **先校验后提交**：类型存在且可实例化、父/节点存在、父子环、重名、属性存在且可按目标类型收敛、
  删除根节点拒绝、操作路径重叠拒绝；任一失败整批不提交。
- **临时节点**：`create` 在校验阶段实例化临时 Node，失败时销毁；成功时由 action 接管，
  不会泄漏。
- **重叠**：同一批内同一节点（或其祖先/后代）不允许被两个操作同时命中；
  这同时阻止了 create 后立即引用新节点。
- **重名**：`create` 与已有子节点重名时自动加序号（`Marker` → `Marker2`），
  并在 `warnings` 写 `kind=name_conflict`、`requested`、`name`。
- **删除统计**：`removed` 是删除操作数；`removed_subtree` 是被删子树总节点数，
  **包含被删节点本身**（删 Parent + Child 时为 2）。
- **dry-run**：返回 `steps`（每步计划）、`warnings`；`applied=false`，`undo_seq=0`，
  不创建 action，不改节点。
- **undo_seq**：当前是模块内单调计数器，不是 `EditorUndoRedoManager` 的 history/action id；
  会话/重启后不保证与撤销栈编号一一对应。
- **action 内容**：create 记录 `add_child` + `set_owner`，undo 记录 `remove_child` + 引用；
  delete 记录 `remove_child` + do 引用，undo 记录 `add_child` + `set_owner`；
  set 记录 `add_do_property`/`add_undo_property`；reparent 记录 remove/add/move；
  同一父节点内的移动只记录 `move_child`。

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
| 构建 | 上面的 scons | `BUILD_EXIT=0` | `%TEMP%\agent-build-g3a-7.log` |
| L1 | `godot.windows.editor.x86_64.console.exe --test --test-case="[Agent]*"` | 5 cases / 108 assertions，0 failed | `%TEMP%\l1-agent-tests-g3a-3.log` |
| G3a | `D:\Dev\Python315\python.exe tests\g3_smoke.py` | 53 passes / 0 fails，`G3_RESULT=PASS` | `%TEMP%\g3-smoke-final2.log` |
| G1 回归 | `python tests\g1_smoke.py` | 79 passed / 0 failed | `%TEMP%\g1-smoke-g3a-final.log` |
| G2 回归 | `python tests\g2_smoke.py` | 103 passed / 0 failed | `%TEMP%\g2-smoke-g3a-final.log` |
| C6 回归 | `python tests\c6_game.py` | 3/3；只读 5 / 写 6 / 危险 9 | `%TEMP%\c6-g3a-final.log` |
| 契约门 | `python tools\check.py` | 10 tools / 12 capabilities / 8 Python files | 终端输出 |

G3 真机断言覆盖：

- 编辑器写档 `scene.mutate` 可见（7 个产品工具），只读档不可见（5 个），
  danger 会话受 host 写档封顶（7 个且可见）；
- dry-run create 不改场景、`undo_seq=0`；
- 未知类型、未知属性、`scene_path` 不匹配、缺失节点均拒绝；
- 100 节点批量创建一次 undo 全部回退、redo 全部恢复；
- set 的 `visible`/`position` 生效并 undo 恢复；
- 删除 Parent（含 Child）后两者消失，`removed_subtree=2`，undo 后父子恢复；
- reparent 到 Marker 生效并 undo 回根；
- 重名 create 生成 `Marker2` 与 `warnings`；
- 批量中第二个操作失败时，第一个临时节点不落地（原子性）。

**已知未覆盖**：G0 本轮没有作为 G3 门禁重跑；最近一次 G0 重跑出现 patch 门限/退出码波动，
需要单独归因，不能把 G0 写成当前全绿。G3a 改动只新增工具/参数类型，G1/G2/C6 已回归通过。

## 5. 复现步骤

```powershell
cd E:\GitHub\我的项目\godot-agent-v2-wt
D:\Dev\Python315\python.exe tests\g3_smoke.py --timeout 90
python tools\check.py
```

L1 需要 `tests=yes` 构建；跑完后建议重新做一次普通构建，避免测试框架影响 G0 patch 计时。

## 6. 下一步

1. G3b 资源域：先定 `ResourceHandle` 租约与强引用缓存，再实现 `resource.query/mutate/import`
   和创建→挂载→保存→重开。
2. 场景 `open/save` 与删除子树后的 `stale_handle`。
3. 再评估 `base_version`、`signal_connect`、组、实例化与批量 delete 的确认门。
