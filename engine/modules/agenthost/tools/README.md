<!--
dir
purpose: 工具层根：参数校验、能力位三次校验中的第三层
owner: engine
layer: 3
depends: [protocol, handle, undo, metrics]
forbidden: [io]
-->
# engine/modules/agenthost/tools/ — 工具层

这一层是"agent 能做什么"的唯一清单所在。一个工具 = 一条 `ToolDef`
（声明）+ 一个 `ToolFn`（实现）。声明与实现同处一个文件，改一个不会忘记改另一个。

## 两个子目录

| 目录 | 放什么 |
|---|---|
| `builtin/` | T1 只读工具的实现，一个命名空间一个文件 |

后续里程碑会加 `undo_tools/`（需要撤销的写工具）、`ui_tools/`（UX 操作），
每个都必须在 `specs/layout.toml` 里登记后才能建目录——`tools/check-layout.py`
会拒绝未登记的目录。

## 能力位校验的三层（本层是第三层）

| 层 | 谁做 | 失败表现 |
|---|---|---|
| 1. 启动层 | 启动参数（`--agent-allow-danger` 与否） | 能力位根本授不出去 |
| 2. 会话层 | `agent.hello` 时"请求 ∩ 启动" | `capability_denied` + `data.missing` |
| 3. 工具层 | 每个 `ToolDef.capability` 与本会话能力位比对 | `tool_not_visible` |

第三层的意义：即使会话层错误地授了某个能力位，一个声明了
`capability = "fs.write"` 的工具也不会被可见到。**"工具不存在"和"你没权限"
对外返回同一个错误**（`tool_not_visible`），否则 `tools.list` 就变成了一个
枚举类名/工具名的接口。

## 工具为什么必须声明式

`ToolDef` 是 POD（`const char*` + 枚举 + 函数指针），工具表可以是静态数组：

- 没有动态初始化顺序问题（模块初始化时机不像 main 那样可控）；
- `tools.list` 的 etag 只依赖静态内容，天然稳定；
- schema 由声明**生成**，不手写——手写 schema 与实现分叉是迟早的事。

新增一个工具的完整步骤见 `docs/06-tool-surface.md`，最短版本：

1. 在 `specs/tools/<namespace>.toml` 加 `[[tool]]`（先改规范）；
2. 在 `tools/builtin/<namespace>_tools.cpp` 加 `ToolDef` + `ToolFn`；
3. 在 `register_builtin_tools` 里 `registry.add(...)`；
4. 跑 `python tools/gen-protocol.py --check` 与 `python tools/check-layout.py`。

## 只读优先

M1 只实现 `tier = "T1"` 且 `capability` 以 `.read` 结尾的工具。
写工具的准入条件写在 `docs/07-safety-undo.md`：必须有逆操作、必须进
`EditorUndoRedoManager`、必须能被 `undo/` 回滚。在 `undo/` 落地之前，
任何 `undo = true` 的工具都不许注册——否则 agent 写坏的东西撤不回来。