# G87：Image / ArrayMesh 语义工具

> 状态：已实现并真机验收。工具面 **106 → 108**，能力位仍 **12**，T3 仍 **23**。
> 新增 `image.mutate`（T2 / `resource.write`）与 `mesh.mutate`（T2 / `resource.write`），
> 都是 `dry_run=true`、主线程执行；不恢复 v1 的逐动作低层工具。

## 1. 为什么先补这两个域

G86 之后的六个硬缺口里，Image/Texture 与 ArrayMesh 是最像“资源域”的两个：它们不是
场景树操作，也不是通用反射能稳定覆盖的批量数组操作。继续用 `engine.object` / `engine.call`
逐属性拼装，模型要自己处理像素格式、mipmap、surface 数组格式、索引范围和保存路径，既慢又容易错。

因此 G87 只加两个高层入口，动作集中在 `action` 上：

| 工具 | 能力位/档 | 动作 |
|---|---|---|
| `image.mutate` | `resource.write` / T2 | `create` `load` `get` `set_pixels` `fill` `fill_rect` `resize` `flip` `convert` `mipmaps` `texture` `save` |
| `mesh.mutate` | `resource.write` / T2 | `create` `load` `get` `add_surface` `clear` `trimesh_shape` `save` |

两者返回资源句柄，后续可用 `resource.query` / `resource.release` 统一管理；不新增能力位。

## 2. `image.mutate`

### 2.1 创建与加载

- `create`：`width/height` 各 1..4096，总像素 ≤ 16,777,216；`format` 限
  `l8/la8/r8/rg8/rgb8/rgba8/rgba4444/rgb565/rf/rgf/rgbf/rgbaf/rh/rgh/rgbh/rgbah/rgbe9995`；
  `mipmaps` 默认 false；`color` 初始化整图；`data_base64` 必须与目标格式的原始字节数一致。
- `load`：从沙箱内图片路径直接 `Image::load`，PNG/JPG/WebP/TGA/BMP/SVG 等由 Godot 支持；
  返回会话资源句柄，不经过导入器。
- 创建/加载都通过 `ResourceStore` 的空路径句柄租约，不写 `ResourceStore` 的导入路径索引。

### 2.2 读取

- `get` 返回 `width/height/format/format_id/mipmaps/compressed/used_rect/data_bytes/revision`。
- `region={x,y,width,height}` 可选，最多返回 4096 个像素，每个 `{x,y,color:{hex,rgba}}`；
  越界或超大整批拒绝。
- `include_data=true` 返回原始字节 base64、`data_bytes` 与 SHA-256；单次最多 4 MiB。

### 2.3 像素与整图编辑

- `set_pixels`：最多 4096 个 `{x,y,color}`；颜色支持 `#RRGGBB[AA]`、`[r,g,b(,a)]`、
  `{r,g,b,a}`；坐标越界整批拒绝；`dry_run` 只校验不写。
- `fill` 整图填充；`fill_rect` 用 `rect={x,y,width,height}` 填矩形，矩形必须完全在图内。
- `resize`：`width/height` 1..4096，`interpolation=nearest/bilinear/cubic/trilinear/lanczos`，
  默认 bilinear。
- `flip`：`axis=x|y|xy`。
- `convert`：只在未压缩格式间转换；`mipmaps` 生成 mipmap。
- 压缩格式（DXT/ETC/ASTC 等）拒绝逐像素编辑，返回 `invalid_params`，避免产生不可控的重压缩。

### 2.4 纹理与保存

- `texture` 从当前 Image 创建 `ImageTexture`，返回新的独立资源句柄；不改变源 Image 句柄。
- `save` 只接受 `handle`，`path` 是输出路径，限 `.png/.jpg/.jpeg/.webp`；目标已存在必须
  `overwrite=true`。非 dry-run 未确认返回 `confirmation_required`，确认后 PNG 用
  `save_png`，JPG/WebP 固定质量 0.85。
- 图片保存不把 `.png` 路径写回 `ResourceStore` 路径索引，避免与导入产生的
  `CompressedTexture2D` 同路径冲突；需要进入导入管线时显式调用 `resource.import`。

## 3. `mesh.mutate`

### 3.1 创建、加载与查询

- `create` 创建空 `ArrayMesh`；`load` 只接受 `.res/.tres`，且资源类型必须是 `ArrayMesh`。
- `get` 返回 `surface_count` 与每个 surface 的
  `index/primitive/name/vertex_count/index_count/format/material_handle`；
  `include_arrays=true` 返回简化数组快照，单次最多 4096 项。

### 3.2 添加表面

- `primitive=points/lines/line_strip/triangles/triangle_strip`，默认 `triangles`。
- `arrays` 支持 `vertices/normals/tangents/colors/uvs/uv2s/bones/weights/indices`。
- 顶点支持嵌套 `[[x,y,z],...]` 或扁平 `[x,y,z,...]`；法线、切线、颜色、UV、bone、weight
  必须逐顶点对齐；索引必须在顶点范围内。
- 单 surface 顶点上限 65,536，索引上限 262,144；`dry_run` 只校验不添加。
- 不提供单 surface 删除或 surface 材质槽设置；当前只能 `clear` 后重建。

### 3.3 清空、形状与保存

- `clear` 清空全部 surface；非 dry-run 未确认返回 `confirmation_required`。
- `trimesh_shape` 调用 `ArrayMesh::create_trimesh_shape()`，返回
  `ConcavePolygonShape3D` 句柄；不修改源网格。
- `save` 只接受 `handle`，`path` 限 `.res/.tres`，覆盖规则与确认门同上；保存成功后把路径
  写回该资源句柄。

## 4. 一致性与边界

- 两个工具的资源级内存编辑**不写 `UndoRedo`**，返回 `undo_recorded=false`；这与现有
  `resource.mutate` / `material.mutate` 的资源级做法一致。`save` 与 `mesh.clear` 是破坏性
  磁盘/数据动作，走动态确认门。
- `image.mutate save` / `mesh.mutate save` 的 `handle` 是目标，`path` 是输出；不再把
  `path` 当目标解析，避免“exactly one of handle or path”与保存路径冲突。
- 两者都只允许主线程；不引入后台烘焙、Skeleton、LightmapGI/VoxelGI。那是后续独立产品边界。
- 保存图片不会自动导入；保存网格会写回资源路径，但不会自动重新导入。

## 5. 构建与真机验收

构建（`D:\godot-master\godot-master`）：

```powershell
$env:PYTHONPATH="$env:TEMP\scons_pkg"
& D:\Dev\Python315\python.exe -c "import sys; from SCons.Script import main; sys.exit(main())" `
  platform=windows target=editor module_agenthost_enabled=no module_agent_enabled=yes accesskit=no d3d12=no -j6
```

- 首次构建缺 `ImageTexture`、`ConcavePolygonShape3D` 头，补
  `scene/resources/image_texture.h` 与 `scene/resources/3d/concave_polygon_shape_3d.h` 后通过；
  过程日志 `%TEMP%\g87-build-1.log`。
- 最终构建 `%TEMP%\g87-build-4.log`，EXIT=0。

真机测试 `tests/g87_image_mesh.py` 通过外部桥启动真实编辑器，使用 `g7-project` 夹具复制到
临时目录，避免污染仓库；覆盖工具可见性、Image 创建/读取/像素/填充/翻转/缩放/转换/mipmap/
纹理/PNG 保存重载，以及 ArrayMesh 创建/加面/查询/保存重载/Trimesh/清空确认门。

| 项 | 结果 |
|---|---|
| `tests/g87_image_mesh.py` | **34 / 0**（`%TEMP%\g87-test-4.log`） |
| `tests/g64_fourteen_capabilities.py` | **53 / 0**（108 工具口径） |
| `tests/g65_unified_object.py` | **75 / 0** |
| `tests/g76_tools.py` | **167 / 0** |
| `tests/g80_network.py` | **21 / 0** |
| `tools/check.py` | **108 tools / 12 capabilities / 96 Python files**，OK（`%TEMP%\g87-check-1.log`） |

## 6. 未覆盖

- 纹理保存为 `.tres/.res`、Texture2D 资源包装与导入设置，仍走 `resource.save` / `resource.import`。
- Skeleton 编辑、LightmapGI/VoxelGI 烘焙、游戏内任意脚本仍未开放；游戏侧继续推荐
  `runtime.command` 或项目脚本。
- 网格 surface 删除、材质槽、LOD、压缩/优化未提供；需要时另设窄口工具。
