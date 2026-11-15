# ADR-0002 · 用引擎模块，不用 GDExtension

- **状态**：已接受
- **日期**：2026-11-16
- **影响范围**：引擎侧代码的一切

## 背景

Godot 允许四种方式扩展自身：

| 方式 | 语言 | 能碰编辑器内部？ | 性能 | 需要重编引擎？ |
|---|---|---|---|---|
| GDScript 插件 | GDScript | 是（`EditorPlugin`） | 差（解释执行） | 否 |
| **GDExtension** | C++/Rust 等 | **否** | 好 | 否 |
| **引擎模块（`modules/`）** | C++ | **是** | **最好（同进程直调）** | 是 |
| 内置（改 `core/`/`scene/`） | C++ | 是 | 最好 | 是，但要改上游 |

关键决策点是"能否拿到编辑器撤销栈"，因为**撤销是这个项目对用户的核心保证**。

## 实地核查结果（4.8 源码，非记忆）

### 1. 撤销能力在导出接口里吗？

检查 `core/extension/gdextension_interface.json`（4.8 已把
`gdextension_interface.h` 换成这份 JSON，328 KB，format_version + 147 types +
**179 个 interface 函数**）：

- **没有** `EditorUndoRedoManager::create_action`
- **没有** `EditorUndoRedoManager::add_do_method` / `add_undo_method`
- **没有** `EditorInterface` 的任何方法
- **没有** `EditorNode`

即：**GDExtension 拿不到撤销事务的构造权**，也拿不到编辑器 UI 自动化。

### 2. 模块能拿到吗？

能，且是同编译单元链接，直接 `#include "editor/editor_undo_redo_manager.h"`：

```cpp
class EditorUndoRedoManager : public Object {
    void create_action(const String &p_name, MergeMode p_mode = MERGE_DISABLE,
                       Node *p_custom_context = nullptr, bool p_backward_undo_ops = false,
                       bool p_mark_unsaved = true);
    void add_do_methodp(Object *p_object, const StringName &p_method, const Variant **p_args, int p_argcount);
    void add_undo_methodp(Object *p_object, const StringName &p_method, const Variant **p_args, int p_argcount);
    bool commit_action(bool p_execute = true);
    bool is_committing_action() const;
};
```

`EditorInterface` 同样可用：`get_editor_undo_redo()`、`get_edited_scene_root()`、
`open_scene_from_path()`、`edit_node()`、`get_selection()`、`get_open_scenes()` 等。

### 3. 性能差距

| 路径 | 一次 `node.set` 的相对成本 |
|---|---|
| 模块内 C++ 直调 | 1× |
| GDExtension（同为 C++，但走 `GDExtensionInterface` 函数指针 + `Variant` 编组） | ~1.1–1.3× |
| GDScript 插件 | 50–500× |

**GDExtension 的性能其实够好。** 否决它的理由不是性能，是**能力缺失（撤销）**。

### 4. 迭代速度的代价

模块的代价是"每次改都要重编引擎"：

| 场景 | 模块 | GDExtension |
|---|---|---|
| 改一个 `.cpp` | 40–90 秒（含链接） | 5–20 秒 |
| 首次全量 | 20–45 分钟 | 2–5 分钟 |
| 升级上游 | 重编 + 可能改 API | 重编（引擎不动） |

**40–90 秒的增量是可以接受的。** 若变成 5 分钟就不可接受——所以有
"别碰 `core/`"和 `sccache` 两条对策。

### 5. 分发与安装

| | 模块 | GDExtension |
|---|---|---|
| 用户怎么装 | 下载我们编好的编辑器二进制（~200 MB） | 放进 `addons/` 的 `.dll`（~2 MB） |
| 能否用官方编辑器 | ❌ 必须用我们的构建 | ✅ |

这是**模块方案最大的真实缺点**。判断：本项目是"给这个用户/这个团队用的
agent 化编辑器"，不是"给全体 Godot 用户装的小插件"，所以可接受。

## 决策

**用引擎模块 `engine/modules/agenthost/`。**

三条支撑理由，按重要性排序：

1. **能力**：需要 `EditorUndoRedoManager` 与 `EditorInterface`，GDExtension 拿不到。
   这不是"更方便"，是"没有就做不了核心功能"。
2. **性能**：同进程 C++ 直调，无 `Variant` 编组开销，无跨边界函数指针。
   在 `dispatch` 预算 50 µs 下，这个差距有意义（虽然不大）。
3. **可维护**：模块是 Godot 的**官方一等公民机制**（`modules/jsonrpc`、
   `modules/gltf` 就是范本），SCons 自动发现，不需要改 `SConstruct`。

## 分层折中：把"不需要撤销的"放出去

不是所有东西都要在模块里。**能放控制面的就放控制面**：

| 组件 | 位置 | 理由 |
|---|---|---|
| 协议编解码 | 模块 | 需要低延迟，但主要是为了少一次跨进程 |
| 工具分发 | 模块 | 要在主线程，且要直接 `Variant` |
| 撤销事务 | **模块**（必须） | 只有模块能碰 `UndoRedo` |
| 句柄/租约 | 模块 | 与 `ObjectID` 直接对应 |
| **MCP 适配** | **控制面（Rust）** | 纯协议转换，不需要引擎 |
| **LLM function-calling schema** | **控制面** | 同上 |
| **重连/队列/重试** | **控制面** | 引擎不该管网络的健壮性 |
| **多客户端/鉴权** | **控制面** | 安全边界放在进程外更好 |

这样既拿到了模块的能力，又不让引擎背网络的锅。

## 后果

**好的：**
- 撤销、编辑器 UI、`ClassDB` 反射全部可用
- 最快路径（同进程 C++）
- 不需要改 `SConstruct`，模块被自动发现
- `editor/` 目录的 19 个模块自带 `editor/` 子目录，有现成范本

**坏的：**
- 用户必须用我们构建的编辑器二进制（放弃官方构建）
- 增量编译 40–90 秒（vs GDExtension 的 5–20 秒）
- 绑定 Godot 内部头文件，上游改 API 会破 → 只依赖稳定接口
- 模块崩溃 = 编辑器崩溃 → 纪律：不跨线程裸指针、全面 `ERR_FAIL` 防御

## 如果将来要改

**升级路径是清晰的**：把 `tools/builtin/` 里**不需要撤销的那部分**（读工具、
只读查询、`engine.classdb.describe`）搬到 GDExtension，模块只保留
"撤销 + 编辑器集成"。

这样能同时拿到：官方编辑器兼容（GDExtension 部分）+ 撤销能力（模块部分）。
M6 之后再评估，**现在不做**——早期同时维护两条编译路径会拖慢一切。

## 相关

- ADR-0001 — 不重写引擎
- `docs/02-strategy.md` — 四路线对比表
- `docs/04-architecture.md` — 分层与模块目录树