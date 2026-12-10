# G91：MultiMesh 资源语义工具

> 状态：**已完成**。工具面 **113 → 114 个产品工具 / 12 个能力位
> （T1 38 / T2 50 / T3 26）**。本轮新增第 114 个工具 `multimesh.mutate`，
> 覆盖 MultiMesh 的创建、加载、元数据读取、批量实例写入、清空与保存。
> 真机 `tests/g91_multimesh.py` 窗口模式 **35/0**，headless **32/0（5 项渲染相关跳过）**。

## 1. 为什么补这一块

MultiMesh 是 Godot 里批量绘制大量相同网格的标准资源，但 v2 之前没有专用入口：

- `resource.mutate` 只能改属性，无法按索引批量写实例变换/颜色/自定义数据；
- `engine.object` 能做，但每次一个 `set_instance_transform`，4096 个实例就是 4096 次调用；
- 脚本或 `runtime.script` 能做，但绕过了参数校验、dry-run 与确认门；
- 逐实例数据没有统一回读，agent 无法确认写入是否越界、颜色是否启用、格式是否匹配。

G91 按 v2 的“语义工具 + 通用导轨 + 窄口”处理：新增一个 T2 资源工具，
把“创建/读/批量写/清空/保存”收进一个 action 入口，不恢复 v1 的逐实例低层工具。

## 2. 契约

`specs/tools/asset.toml` 的 `multimesh.mutate`：

| 项 | 值 |
|---|---|
| capability | `resource.write` |
| tier | `T2` |
| thread | `main` |
| dry_run | `true` |
| 确认门 | `clear` / `save` 在非 dry-run 时必须 `confirm` |
| 句柄 | `create` / `load` 返回会话级资源句柄 |

`action` 枚举：`create | load | get | set | instances_set | clear | save`。

参数：

| 参数 | 类型 | 说明 |
|---|---|---|
| `handle` | int | 已租用 MultiMesh 句柄 |
| `path` | string | `load`/`get` 的输入路径；`save` 的输出路径 |
| `mesh_handle` / `mesh_path` | int / string | 可选网格源，二者最多一个 |
| `instance_count` | int 0..65536 | 实例数 |
| `visible_instance_count` | int -1..65536 | 可见实例数，-1 表示全部 |
| `transform_format` | string `2d|3d` | 无默认值；`create` 缺省按 `3d` |
| `use_colors` | bool | 是否启用逐实例颜色 |
| `use_custom_data` | bool | 是否启用逐实例自定义数据 |
| `include_instances` | bool 默认 false | `get` 是否回读实例 |
| `instance_limit` | int 默认 16，0..256 | `get` 最多回读多少条 |
| `instances` | array | `instances_set` 的编辑列表，最多 4096 条 |
| `overwrite` | bool 默认 false | `save` 是否覆盖已有文件 |

`transform_format` 特意不设 schema 默认值：默认值会被 dispatcher 注入
`args`，让 `set` 每次都被当成“显式要求 3d”，从而把已切到 2d 的资源改回去。
“未提供”必须保持为真正的未提供。

## 3. action 语义

| action | 语义 |
|---|---|
| `create` | 新建 MultiMesh，可选挂 `mesh_path`/`mesh_handle`，设置格式、颜色/自定义数据开关与实例数，租用并返回句柄 |
| `load` | 从 `res://` 的 `.res`/`.tres` 加载，必须是 MultiMesh，租用并返回句柄 |
| `get` | 读元数据；`include_instances=true` 时按 `instance_limit` 回读实例快照 |
| `set` | 改 mesh、`use_colors`、`use_custom_data`、`transform_format`、`instance_count`、`visible_instance_count` |
| `instances_set` | 按索引批量写 transform / color / custom_data；先全量校验，再应用 |
| `clear` | 确认后先 `visible_instance_count=-1`，再 `instance_count=0` |
| `save` | 确认后用 `ResourceSaver` 写 `.res`/`.tres`，并可 `overwrite` |

`set` 的格式/开关约束：Godot 的 `MultiMesh` 在 `instance_count>0` 时拒绝
`set_transform_format/set_use_colors/set_use_custom_data`。工具在写入前检查
目标实例数：`target_count>0` 且格式/开关变化时返回 `precondition_failed`，
`fix` 明确要求先把 `instance_count` 设为 0。若同一次调用同时给
`instance_count=0` 和新的 `transform_format`，工具会先清空再改格式，允许
一次完成，不需要两次往返。

`instances_set` 的 transform 解析：

- 3D：12 个数的 row-major 数组（basis 9 + origin 3）、`{basis, origin}`，
  或 `{position, rotation_degrees, scale}`；
- 2D：6 个数 `[x.x, x.y, y.x, y.y, origin.x, origin.y]`，或 `{x, y, origin}` /
  `{position, rotation}`；
- `color` / `custom_data` 都按 0..1 的 RGBA 解析；对应开关未开启时返回
  `precondition_failed`，不是静默忽略；
- 索引越界、空编辑、未知字段组合返回 `invalid_params`；
- 应用后回读前 8 条，`instances_truncated` 表示后面还有。

`save` 的 `handle` 与 `path` 不是“二选一目标”：`path` 是输出文件，
所以 save 分支只按 `handle` 解析目标，避免通用 target 解析把输出路径
误当成第二个资源目标。

## 4. 返回形状

`create` / `load` / `get` 的公共元数据：

```json
{
  "instance_count": 4,
  "visible_instance_count": -1,
  "transform_format": "3d",
  "use_colors": true,
  "use_custom_data": true,
  "has_mesh": true,
  "mesh_class": "BoxMesh",
  "mesh_path": "res://box_mesh.tres",
  "aabb": {"position": [-0.5, -0.5, -0.5], "size": [1.0, 1.0, 1.0]}
}
```

`get` 的实例快照：

```json
{
  "instances": [
    {
      "index": 0,
      "transform": {
        "basis": [1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0],
        "origin": [1.0, 0.0, 0.0]
      },
      "color": [1.0, 0.0, 0.0, 1.0],
      "custom_data": [0.0, 0.0, 1.0, 0.5]
    }
  ]
}
```

`instances_set` 返回 `count`、`indices`、`applied`、`revision`，以及应用后的
前 8 条 `instances`；`save` 返回 `saved`、`bytes`、`path`、`revision`。
资源内容修改不进入 `UndoRedo`，也不改 `scene_version`；撤销由调用方重新
写入旧实例或重新加载资源完成。

## 5. 实现位置

| 文件 | 变化 |
|---|---|
| `specs/tools/asset.toml` | 新增 `multimesh.mutate` 契约 |
| `engine/modules/agent/register_tools.cpp` | 生成器重写为 114 工具 |
| `engine/modules/agent/resource/asset_tools.h` | 声明 `tool_multimesh_mutate` |
| `engine/modules/agent/resource/asset_tools.cpp` | 新增 MultiMesh 辅助函数与 action 实现 |
| `tests/fixtures/g91-project/` | 最小工程与 `box_mesh.tres` |
| `tests/g91_multimesh.py` | 新建，覆盖创建/读取/写入/清空/保存/加载 |

实现只依赖 `scene/resources/multimesh.h`、`ResourceSaver`/`ResourceLoader`
与现有资源句柄层，不引入 editor-only 头文件，也不新增第三方依赖。

## 6. 构建与验收

| 项 | 结果 |
|---|---|
| 编辑器构建 | `%TEMP%\g91-build-7.log` EXIT=0，15.09s |
| G91 真机（窗口） | `tests/g91_multimesh.py --windowed` **35/0**（`%TEMP%\g91-test-windowed-4.log`） |
| G91 真机（headless） | 32/0，5 项实例回读跳过（`%TEMP%\g91-test-headless-5.log`） |
| G64 回归 | 53/0 |
| G65 回归 | 75/0 |
| G76 回归 | 167/0 |
| G80 network 回归 | 21/0 |
| G87 回归 | 34/0 |
| G88 surface 回归 | 44/0 |
| G89 回归 | 29/0 |
| G90 回归 | 32/0 |
| `tools/check.py` | **114 tools / 12 capabilities / 101 Python files**，OK |

G91 覆盖：工具可见与 114 工具口径、create 返回句柄与元数据、默认实例读取、
`instances_set` dry-run/写入/回读、越界索引拒绝、可见实例数、实例数缩减、
格式变更前置检查、`instance_count=0` 与格式原子切换、2D transform 写入、
clear 确认门与清空、save dry-run/确认门/落盘、load 与按路径 get、
不支持的扩展名、两个网格源冲突、未知句柄。

**headless 限制**：MultiMesh 的逐实例数据存放在 `RenderingServer`，headless
的 dummy renderer 不保存实例数据，`get_instance_transform()` 会回 identity。
因此 headless 下工具仍会发出写入，但实例回读不能作为验收证据；完整断言必须
用 `--windowed` 跑。G91 测试在 headless 下显式打印 5 条 `SKIP`，不把跳过
当成通过。

## 7. 边界

- 只做资源层，不直接挂到 `MultiMeshInstance3D` 节点；挂接仍用 `scene.node.set`
  或 `resource.mutate`。
- 不暴露 `buffer` 原始数组、物理插值、自定义 AABB；这些仍走
  `resource.mutate` / `engine.object`。
- `instance_count` 上限 65536，单次 `instances_set` 上限 4096 条；
  `get` 最多回读 256 条。
- 2D transform 只支持 6 数、`{x,y,origin}` 与 `{position,rotation}`，
  不覆盖完整 skew/scale 组合。
- 资源内容修改不持久化到磁盘，除非显式 `save`；`save` 不清空句柄，
  后续仍可继续编辑。
- 格式/颜色开关变更要求空 MultiMesh 是 Godot 的硬约束，不是工具限制；
  工具用 `precondition_failed` 暴露它，不静默失败。
