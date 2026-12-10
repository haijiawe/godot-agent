# specs — 机器可读契约

`specs/` 是产品工具与能力位的单一来源；`engine/modules/agent/register_tools.cpp`
由它生成，不手改。

| 文件 | 作用 |
|---|---|
| `capabilities.toml` | 12 个能力位；名字必须与 `core/capability.cpp` 的 `CAPABILITIES[]` 表一致（表缺失时生成器回退解析 `has_name_static()`） |
| `tools/workspace.toml` | `workspace.*` 工具元数据与参数 |
| `tools/scene.toml` | `scene.*` 工具元数据与参数 |
| `tools/resource.toml` | `resource.*` 工具元数据与参数 |
| `tools/runtime.toml` | `runtime.*` 工具元数据与参数 |
| `tools/editor.toml` | `editor.open` / `editor.selection` / `editor.undo` |
| `tools/task.toml` | `task.plan` / `task.status`；`task.plan` 的步骤可带 `match` 参数子集 |
| `tools/git.toml` | `git.checkpoint` / `git.restore` 工具元数据与参数 |

## 生成与校验

```text
python tools/gen-tool-specs.py          # 重新生成 register_tools.cpp
python tools/gen-tool-specs.py --check  # 只校验是否漂移（CI/提交前）
python tools/check.py                   # 契约 + Python 语法，不需要引擎
```

生成器会拒绝：未知字段、重复工具/参数、未知能力位、`requires` 指向未知能力、
`required` 参数同时带默认值、类型与默认值不匹配、`min > max`、默认值越界，
以及 `specs` 与 `capability.cpp` 的能力位不一致。

工具实现函数仍写在 C++；`specs` 只拥有注册元数据（名字、摘要、能力位、
可见性、参数表）。新增工具的顺序是：实现函数 → 在 `specs/tools/*.toml`
增加条目 → 跑生成器 → 编译 → 真机确认 `tools.list` 可见。
