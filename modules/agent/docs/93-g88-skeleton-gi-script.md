# G88：Skeleton / GI 烘焙 / Mesh surface / 受限游戏脚本

> 状态：已实现并真机验收。工具面 **108 → 111**，能力位仍 **12**，
> T1 38 / T2 47 → **49** / T3 23 → **24**。
> 新增 `skeleton.mutate`、`gi.bake`、`runtime.script`，并扩展 `mesh.mutate` 的
> `remove_surface` / `set_material`；不恢复 v1 的逐动作低层工具。

## 1. 范围

G87 之后的剩余硬缺口按“能不能稳定用语义工具表达”拆成四块：

| 工具 | 能力位/档 | 新增内容 |
|---|---|---|
| `skeleton.mutate` | `scene.write` / T2 | `get` `add_bone` `set` `reset` `clear` `skin_create` |
| `gi.bake` | `scene.write` / T2 | LightmapGI / VoxelGI 烘焙，可选保存场景 |
| `mesh.mutate` | `resource.write` / T2 | 新增 `remove_surface`、`set_material`，`get` 补 `material_path` |
| `runtime.script` | `runtime.control` / T3 | debug 游戏进程内实例化 `res://` GDScript 并调用一个方法 |

不新增能力位；`runtime.script` 走动态确认门。

## 2. `skeleton.mutate`

### 2.1 读取

- `node` 必须是编辑场景里的 `Skeleton3D`，路径为逻辑路径（`/root/Main/Rig`）。
- `get` 返回 `bone_count/motion_scale/show_rest_only` 与每根骨骼的
  `index/name/parent/rest/pose/global_rest/global_pose/enabled/skin_scale`。
- `rest` / `pose` 都是 `{position:[x,y,z], rotation:[x,y,z,w], scale:[x,y,z]}`。
- 关节上限 4096；`bone` 或 `bone_name` 二选一，找不到返回 `not_found` 并带可用骨骼名。

### 2.2 写入

- `add_bone`：`name` 必填；`parent` 或 `parent_name` 指定父骨，默认 `-1`；
  `rest` 可带 `position/rotation/rotation_degrees/scale`，也可直接用顶层
  `position/rotation/rotation_degrees/scale`。新骨追加到末尾，返回 `index`。
- `set`：至少改一个字段，支持 `rest`、pose 三件套、`enabled`、`skin_scale`、`parent`；
  `parent` 不能指向自己，`parent_name` 必须已存在。
- `reset`：不带 `bone`/`bone_name` 时重置全部；可选 `reset_skin_scale=true`。
- `clear`：走动态确认门，未确认返回 `confirmation_required`；dry-run 返回 `would_clear`。
- `skin_create`：调用 `create_skin_from_rest_transforms()`，返回 `Skin` 资源句柄与
  `bind_count`，后续可用 `resource.query/release` 管理。

### 2.3 Undo/Redo

- `add_bone` / `clear` 的撤销不是“逆操作”，而是记录动作前的完整骨骼快照：
  undo 先 `clear_bones`，再按旧索引重放 name/parent/rest/pose/enabled/skin_scale。
- `set` / `reset` 用属性级 `add_do_property` / `add_undo_property`；
  `add_bone` / `clear` 用方法级 `add_do_method` / `add_undo_method`。
- 所有写操作在 `EditorUndoRedoManager` 里各提交一个独立 action，并带 `[agent] ` 前缀，
  `editor.undo(agent_only=true)` 可撤。
- `skin_create` 只创建资源，不改 Skeleton，`undo_recorded=false`。

## 3. `gi.bake`

### 3.1 通用

- `node` 必须是编辑场景里的 `LightmapGI` 或 `VoxelGI`；`kind` 可省略，按节点类型识别。
- `from` 是烘焙源子树，默认取 GI 节点的父节点；源节点不存在返回 `not_found`。
- 非 dry-run 未确认返回 `confirmation_required`；dry-run 返回 `would_bake=true`，
  不改节点、不写盘。
- 成功后把新资源写回节点并提交一个 `UndoRedo` action；`save_scene=true` 时再调用
  `EditorInterface::save_scene()`，返回 `save_error/scene_saved`。

### 3.2 LightmapGI

- `save_path` 必须是沙箱内 `res://` 的 `.lmbake` 路径；省略时用当前场景 basename +
  `.lmbake`。
- 目标已存在且 `overwrite=false` 返回 `conflict`，并给出 `overwrite=true` 的修复提示。
- `quality=low/medium/high/ultra`，临时设置 `bake_quality` 后调用
  `LightmapGI::bake(from, absolute_path)`。
- 失败时恢复旧 `bake_quality`，返回结构化 `error/error_name`；
  `BAKE_ERROR_NO_LIGHTMAPPER` / `NO_SAVE_PATH` / `NO_MESHES` / `FOREIGN_DATA` 等
  映射为独立错误码。
- 成功时记录 `bake_quality` 与 `light_data` 的前后值；外部 `.lmbake` / 纹理文件
  不在 Undo 范围内，只回滚节点属性。

### 3.3 VoxelGI

- `subdiv` 只接受 64 / 128 / 256 / 512，默认 128。
- 调用 `VoxelGI::bake(from)`；无 `probe_data` 时恢复旧 subdiv 并返回
  `precondition_failed`。
- 成功时记录 `subdiv` 与 `probe_data` 的前后值。

## 4. `mesh.mutate` 的 surface 操作

- `get` 的每个 surface 新增 `material_path`（有材质时）。
- `set_material`：`surface` 从 0 开始，`material_handle` 必须是已租约的 `Material`
  句柄；传 0 清空材质槽。surface 越界返回 `invalid_params`。
- `remove_surface`：surface 越界整批拒绝；非 dry-run 未确认返回
  `confirmation_required`；dry-run 返回 `would_remove_surface`。
- 资源级编辑不写 `UndoRedo`，返回 `undo_recorded=false`；保存仍走 `mesh.mutate save`
  的确认门，保存后重新 `load` 可读回剩余 surface。

## 5. `runtime.script`

### 5.1 边界

- 只在 **debug build** 可用；release 模板返回 `unsupported`。
- 只接受 `res://` 下的 `.gd` 文件；`user://`、绝对路径、非 `.gd` 返回 `invalid_params`。
- 工具为 T3、`runtime.control`、requires `runtime.read`；非 dry-run 未确认返回
  `confirmation_required`，确认后才转发给游戏端点。
- 参数：`run_id`、`path`、`method`（默认 `run`）、`args`（最多 64 个）、`timeout_ms`。
- 游戏端点加载脚本、调用 `new()` 实例化，再调用指定方法；返回值只做 JSON 安全化：
  primitive/Array/Dictionary 原样返回，其它类型转字符串并带 `result_type`。
- 调用结束立即释放脚本实例；`RefCounted` 交给 Variant 管理，`Node` 等非 RefCounted
  用 `memdelete` 释放，避免每调用一次泄漏一个实例。
- `timeout_ms` 是 RPC 等待上限，不是脚本执行的抢占式超时；脚本在游戏主线程上运行，
  死循环仍会卡住游戏进程。这是当前明确的边界。

### 5.2 错误

| 场景 | 错误码 |
|---|---|
| 缺 `run_id` / 空 `method` | `precondition_failed` / `invalid_params` |
| 路径不在 `res://` 或不是 `.gd` | `invalid_params` |
| 文件不存在、脚本解析失败 | `not_found` / `precondition_failed` |
| 脚本没有目标方法 | `not_found`，`data.phase=call` |
| 方法调用失败 | `precondition_failed`，`data.phase=call` |
| 参数超过 64 个 | `too_large` |

## 6. 构建与真机验收

构建（`D:\godot-master\godot-master`）：

```powershell
$env:PYTHONPATH="$env:TEMP\scons_pkg"
& D:\Dev\Python315\python.exe -c "import sys; from SCons.Script import main; sys.exit(main())" `
  platform=windows target=editor module_agenthost_enabled=no module_agent_enabled=yes accesskit=no d3d12=no -j6
```

- 首次构建 `%TEMP%\g88-build-1.log` 失败：`Math_PI` 未声明、`Basis::EulerOrder`
  写法错误、`Window` 类型不完整、`EditorUndoRedoManager` 没有 `Callable` 版
  `add_do_method`。改用字面量 π、全局 `EulerOrder::XYZ`、补
  `scene/main/window.h`、改模板方法后通过。
- `runtime.script` 首次构建 `%TEMP%\g88-build-3.log` 失败：`OS::is_debug_build`
  实际在 `CoreBind::OS`，`Object::callp` 的 `const Variant **` 需要显式转换。
  改用 `CoreBind::OS::get_singleton()->is_debug_build()` 与 `const_cast` 后通过。
- 最终编辑器构建 `%TEMP%\g88-build-5.log`，EXIT=0。
- `template_debug` 重建 `%TEMP%\g88-template-2.log`，EXIT=0，产物
  `bin\godot.windows.template_debug.x86_64.exe` 80,055,296 bytes。

真机结果：

| 项 | 结果 |
|---|---|
| `tests/g88_engine_surface.py` | **44 / 0**（Skeleton、Voxel、Lightmap 结构化、Mesh surface；`%TEMP%\g88-test-2.log`） |
| `tests/g88_runtime_script.py` | **13 / 0**（dry-run、确认门、路径/方法错误、返回值、对象结果释放；`%TEMP%\g88-script-3.log`） |
| `tests/g87_image_mesh.py` | **34 / 0**（`%TEMP%\g88-g87.log`） |
| `tests/g64_fourteen_capabilities.py` | **53 / 0**（111 工具口径） |
| `tests/g65_unified_object.py` | **75 / 0** |
| `tests/g76_tools.py` | **167 / 0** |
| `tests/g80_network.py` | **21 / 0** |
| `tests/g81_export_agent.py` | **14 / 0**（新 `template_debug`） |
| `tools/check.py` | **111 tools / 12 capabilities / 98 Python files**，OK |

VoxelGI 在 headless 下真正烘焙成功并回读 `probe_data`。LightmapGI 在 headless
没有 LightmapperRD，测试只验证“结构化失败/成功二选一”；`baked=true` 这条分支
必须在有渲染与 Lightmapper 的真窗口环境补验。

## 7. 未覆盖 / 已知边界

- LightmapGI 的真烘焙、`.lmbake` 与生成纹理的撤销/清理未验收；当前只回滚节点属性。
- `runtime.script` 不是沙箱：脚本拥有游戏进程权限，能读写 `user://`、改场景、阻塞主线程。
  目前只靠 debug build + `res://` `.gd` + T3 确认门收窄，不面向发布包。
- `skeleton.mutate` 的骨骼快照恢复在 4096 根骨内可用，但没有覆盖超多骨/复杂 Skin
  绑定的性能边界；`skin_create` 只按 rest 生成，不处理动画重定向。
- Mesh 的 LOD、压缩、表面重排仍未提供；surface 编辑不写 Undo。
- 上述工具都不恢复 v1 的逐属性低层工具；继续走“语义工具 + 通用导轨 + 窄口”。
