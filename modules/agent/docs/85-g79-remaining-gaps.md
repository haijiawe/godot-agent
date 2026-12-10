# G79：把 G78 剩下的窄口补完

> G78 的 §4 列了六类“还没有专用入口”的引擎能力。G79 的目标不是给每个 ClassDB 方法
> 开一个工具，而是把**工作流上真会卡住**的窄口补成可验证的入口。结果是
> **103 个工具 / 12 能力位**，`tests/g76_tools.py` 从 140 项扩到 **167 项 0 失败**。

## 1. 本轮补了什么

| G78 的缺口 | G79 的入口 | 边界 |
|---|---|---|
| PhysicsServer 的形状/点查询、运动碰撞 | `physics.query` 新增 `action=point`、`action=shape`、`action=cast_motion`；3D 与 2D 共用入口，`dimension=auto` 按坐标长度推断 | 只读；仍不暴露 `PhysicsServer` 原始单例的写方法 |
| RenderingServer / NavigationServer 等服务器单例 | `engine.object attach singleton` 允许 `PhysicsServer2D/3D`、`RenderingServer`、`AudioServer`、`NavigationServer2D/3D` | 仍然只读绑定 + 显式调用；破坏性方法仍走确认门，不新开反射壳 |
| TileSet / MeshLibrary 深度编辑 | 新 `tileset.mutate`：建 TileSet、加 atlas source、建/删 tile、设 tile size/shape；新 `mesh_library.mutate`：建库、加/删命名 item、mesh 与 transform | 资源级写入，不走 UndoRedo；`dry_run` 在副本上试算，`save=false` 可只算不写 |
| XR / 多人网络 | `runtime.stats` 增加 `multiplayer.{unique_id,is_server,has_peer,peers,peer_count}` 与 `xr.{interface_count,primary_interface,tracker_count,world_scale}` | 只读发现；不建立 XR 会话、不发起 RPC、不改多人状态 |
| 编辑器文件系统目录树 / 批量文件 | `workspace.read mode=tree` 递归列目录；新 `workspace.batch` 批量 copy/move/delete/mkdir | 批量只处理文件；目录移动/删除走 `resource.relocate/delete`，以便引用图检查；`workspace.batch` 需确认 |
| 真实导出二进制 | `export.run` 继续返回 `can_export`、`missing_templates`、`export_error` | 本机没有导出模板，G79 仍未产出真实二进制；这是环境边界，不是工具缺失 |

## 2. 关键实现

- **物理形状查询**：`physics_point` 走 `intersect_point`，`physics_shape` 走
  `intersect_shape`，`physics_cast_motion` 走 `cast_motion`；命中统一返回
  `collider`、`collider_class`、`shape`、`rid`、`position`/`normal` 与安全/不安全比例。
  2D 的 `cast_motion` 没有 rest info 参数，单独分支。
- **服务器单例**：`_singleton_is_attachable` 在 “editor-only 单例” 之外增加白名单，
  仍然拒绝 `OS` 这类非编辑器、非服务器的全局单例；旧 G65 的反向断言保留。
- **导航首次查询**：烘焙/刚打开场景后第一次 `map_force_update` 可能只提交 region，
  尚未生成多边形。查询为空时把每个 region 的 `enabled` 反转再恢复（标脏），
  再 `map_force_update` 一次；诊断字段保留 `map_active`、`map_regions`、`iteration`。
  3D 和 2D 都走这条路径，G76 现在首查即返回路径。
  **G80 更正**：翻转 enabled 仍会输给 `NavRegion2D` 的异步 iteration，现改为
  有界等待 map iteration 变化，见 [86-g80-network-xr-export.md](86-g80-network-xr-export.md) §4。
- **TileSet**：`create` 新建，`add_atlas` 可带真实纹理或生成占位纹理，
  `add_tile` 建图块；已有资源省略 `create` 直接编辑。所有操作在保存前完成，
  保存失败明确返回 `save_failed`。
- **MeshLibrary**：`create` 新建，`add_item` 支持名称、mesh path 与 12 数
  `Transform3D`；省略 mesh 时用 `BoxMesh`，便于从零搭原型。
- **目录树**：`workspace.read mode=tree` 用 `DirAccess` 递归，支持 `depth`、
  `max_entries`、`include_hidden`，返回 `entries`、`count`、`file_count`、
  `dir_count`、`truncated`；根路径 `res://` 也接受。
- **批量文件**：`workspace.batch` 的 `operations` 按顺序执行，先整体预检再写入；
  `dry_run` 返回 `planned`、不改磁盘；失败返回已完成数量与失败下标，不假装原子。

## 3. 验收

`tests/g76_tools.py` 在真引擎上 **167 项 0 失败**（`%TEMP%\g79-g76test-9.log`）：

- 物理：3D/2D 的 `point`、`shape`、`cast_motion` 均命中 `Probe`，`cast_motion` 给出安全比例；
- 导航：3D 烘焙后返回路径并到达；2D 首次查询即返回路径并到达；
- 服务器单例：G65 的 `RenderingServer` 只读调用、`PhysicsServer2D` attach 与 `OS` 拒绝均通过；
- TileSet：dry-run 不落盘、创建 atlas/tile、已有资源二次编辑；
- MeshLibrary：创建 item、item id 回读、资源落盘；
- 目录树：列出 `res://` 条目、找到 `res://main.tscn`、标出目录；
- 批量文件：dry-run 不落盘、copy、move、delete 均验证磁盘结果；
- `runtime.stats`：`multiplayer.unique_id` 与 `xr.interface_count` 可读。

回归（G79 构建，`%TEMP%\g79-reg-*.log`）：G1 83/0、G2 103/0、G3 187/0、C6 3/3、
G64 43/0、G65 75/0、G76 167/0；`tools/check.py` 为 **103 tools / 12 capabilities / 90 Python files**，
`gen-tool-specs.py --check` 通过。夹具里的工具总数断言已同步：G1 默认档 105（含 2 个探针）、
写档 82（含 1 个探针），G2 103，G3 写档 81，C6 三档为 23/42/51。
