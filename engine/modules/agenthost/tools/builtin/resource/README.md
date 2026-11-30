<!--
dir
purpose: 资源与文件工具：元信息、列举、读写、重导入，及引擎信息与视口截图，含路径沙箱 helper
owner: engine
layer: 3
depends: [protocol, handle, undo, event, metrics, dispatch]
forbidden: [io]
-->
# engine/modules/agenthost/tools/builtin/resource/ — 资源 / 文件 / 引擎 / 截图

把原先挤在一个 1580 行 TU（`../resource_tools.cpp`）里的 9 个工具按概念拆成三组，
外加一个共享头与一个薄注册入口；P5 又补了 `material_tools.cpp`（2 个材质工具）。
工具的行为、`ParamSpec`、`ToolDef` 表行与注册顺序逐字不变——这里只是把代码搬进
更小的文件，不改任何语义。

十一个工具：`resource.info`、`resource.list`、`fs.read`、`fs.write`、
`resource.reimport`、`resource.reimport_all`、`engine.info`、`engine.stats`、
`render.screenshot`、`resource.material.get`、`resource.material.set`。命名空间跨
`resource` / `engine` / `render`，能力位与危险档（`T1`/`T2`）都照旧。

## 文件

| 文件 | 内容 |
|---|---|
| `resource_internal.h` | 跨组共享 helper（`namespace agenthost::resource_detail`）：base64 编码、`ResolvedPath` 与路径沙箱解析 `_resolve_path`/`_canonical_for_compare`、路径错误 `_path_failure`；并声明四个子注册函数 |
| `resource_fs_tools.cpp` | `resource.info` / `resource.list` / `fs.read` / `fs.write`，及只被这组用的文件元信息 / UTF-8 探测 / 目录扫描 helper、各自 `ParamSpec` 与 4 行子表 |
| `resource_import_tools.cpp` | `resource.reimport` / `resource.reimport_all`，及分帧重导入状态机、资源树收集 helper、各自 `ParamSpec` 与 2 行子表 |
| `engine_render_tools.cpp` | `engine.info` / `engine.stats` / `render.screenshot`，及性能统计 / 截图编码 helper、各自 `ParamSpec` 与 3 行子表 |
| `material_tools.cpp` | `resource.material.get` / `resource.material.set`，按句柄或 `path` 读写 `Material`；`g_material_cache` 强引用保活 + `clear_material_cache()` 反初始化清理 |
| `resource_tools.cpp` | 薄注册入口：`register_resource_tools(ToolRegistry&)` 按原表顺序依次调四个子注册，一次注册全部 11 个工具 |

每组的工具函数、它的 `ParamSpec`、它的 `ToolDef` 子表都放在**同一个文件的匿名命名空间**里，
子表直接引用同文件的函数指针，不存在跨文件符号；对外的子注册函数在命名命名空间里，
声明集中在 `resource_internal.h`。只被一组用的 helper 留在那组的 `.cpp`，不进共享头。

## 为什么在子目录里

这 9 个工具原先与全部 helper 同在 `../resource_tools.cpp`（1580 行），超过单文件 1500 行
上限（规则 7）；而 `tools/builtin` 的直接子项已顶到规则 3 的宽度上限 15，不能再在那里平铺
新文件。按"分组"收进本目录后：父目录少一个文件、多一个目录，宽度不变，每个 `.cpp` 都在
1500 行以内。规则 3 给的正解就是这个，不是把文件拆成更碎的碎片。

## 依赖方向

`forbidden` 只列 `io`（**允许 editor**），与 `../input/` 一致而非照抄父目录的 `["io","editor"]`：
`resource.reimport` 需要 `editor/file_system/editor_file_system.h`、`render.screenshot` 需要
`editor/editor_interface.h`（均在 `#ifdef TOOLS_ENABLED` 内）。这些是上游 Godot 的 `editor/`，
不是本模块的 `editor/` 目录，依赖方向检查只约束模块内目录，故不违规。`fs.*` 与路径沙箱在
template 构建也要可用，所以共享头不包 `#ifdef TOOLS_ENABLED`；重导入的编辑器依赖才包。

## 铁律

中文字面量一律 `String::utf8(...)` 包裹（裸中文 `const char*` 会被 Latin-1 解码成乱码）。
搬运时所有既有的 `String::utf8` 包裹原样保留。