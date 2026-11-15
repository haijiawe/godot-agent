<!--
dir
purpose: 工具定义，一个命名空间一个文件（scene/resource/fs/editor……）
owner: root
layer: 0
depends: []
forbidden: []
-->
# specs/tools/ — 一个命名空间一个文件

## 现有

| 文件 | 命名空间 | 工具数 | 说明 |
|---|---|---|---|
| `scene.toml` | `scene` | 12 | 场景树读写、节点增删改、信号、撤销、选择 |
| `resource.toml` | `resource` / `fs` / `engine` / `render` | 8 | 资源元信息、文件读写、重导入、引擎统计、截图 |

## 命名空间划分

| 命名空间 | 管什么 | 典型工具 |
|---|---|---|
| `scene` | 场景树（Node）与编辑操作 | `scene.node.create`、`scene.tree.get` |
| `resource` | Resource 对象与其导入 | `resource.info`、`resource.reimport` |
| `fs` | 磁盘文件读写（不是 Resource） | `fs.read`、`fs.write` |
| `editor` | 编辑器全局状态（选择、未保存、撤销栈） | `editor.undo`、`editor.scene.open` |
| `engine` | 引擎全局（版本、统计、ClassDB 反射） | `engine.info`、`engine.classdb.describe` |
| `render` | 渲染输出（截图、视口状态） | `render.screenshot` |

## 一个 `[[tool]]` 块的最小形态

```toml
[[tool]]
name        = "scene.node.get"
summary     = "读一个节点的属性快照"
capability  = "scene.read"
tier        = "T1"
undo        = false
dry_run     = false

[[tool.params]]
name        = "handle"
type        = "integer"
required    = true
description = "节点句柄（来自 scene.tree.get 或 scene.node.find）"

[[tool.returns]]
fields      = ["handle", "path", "type", "properties"]
notes       = "properties 只包含非默认值，见 docs/06"
```

## 约定

- **`name` 用点分层级，`summary` 一句话不超过 40 字。**
- **`capability` 必须是 `specs/capabilities.toml` 里存在的键**，否则生成器报错。
- **会改状态的工具必须写 `undo = true` 并在 `docs/07` 的逆操作表里有对应行。**
- **参数名只用统一表里的 12 个词**，不要发明 `node_path` 这种同义词。
- 无参数工具：**省略所有 `[[tool.params]]` 块**，不要写占位行。

## 检查

```powershell
python tools/check-layout.py      # 目录/文件层面
cargo test -p schema              # 语义层面：capability 存在、参数名合法
```