<!--
dir
purpose: Godot 模块目录（上游约定）：每个子目录一个可独立开关的模块
owner: engine
layer: 4
depends: []
forbidden: []
-->
# engine/modules/ — 上游约定的模块目录

这个目录名和它的发现规则**由上游 Godot 决定，不是我们选的**：

- `SConstruct` 会扫 `modules/*/config.py` 和 `modules/*/SCsub`
- 每个模块可以 `can_build()` 决定自己是否参与构建
- 模块内的 `register_types.cpp` 在引擎初始化时被调用
- 模块可以自带 `editor/` 子目录（19 个上游模块这么做）

所以我们把自有代码放在 `modules/agenthost/`：**零构建系统改动，上游更新不受影响。**

## 现有内容

| 子目录 | 来源 | 我们能改吗 |
|---|---|---|
| `agenthost/` | 我们 | ✅ |
| 其他（`jsonrpc/`、`websocket/`、`gltf/`……） | 上游 | ❌ 只用不改 |

`engine/godot/modules/` 里还有上游的一整套模块（gdscript、mono、jolt_physics…），
那些在挂载点里，与这里无关。

## 为什么不建 `modules/agenthost/` 以外的模块

一个模块 = 一个 `config.py` + 一个 `SCsub` + 一次构建扫描。
拆成多个模块会让"依赖方向"失去编译器保护（跨模块调用没有 layer 约束），
而我们的代码量（目标 ≤ 20k 行）用目录分层就够了。

## 加一个新模块的唯一正当理由

需要**独立开关**——即"不编译这个模块时引擎仍完整可用"，且这个模块有
独立的第三方依赖。目前没有这种需求。

## 相关

- 模块机制的上游范本：`engine/godot/modules/jsonrpc/`（7 个文件，最短的完整例子）
- 我们的模块：[agenthost/](agenthost/README.md)
- 目录规则：[../../docs/10-directory-rules.md](../../docs/10-directory-rules.md)