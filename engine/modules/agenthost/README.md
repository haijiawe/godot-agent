<!--
dir
purpose: 引擎侧全部自有代码的唯一住所；SCons 自动发现的模块根
owner: engine
layer: 2
depends: [metrics]
forbidden: []
-->
# engine/modules/agenthost/ — 引擎内的 agent 宿主

这是整个项目**唯一**写 C++ 的地方。2026-11-30 实测 79 个 C++ 文件 / 30,977 行。

早期设的"≤ 20,000 行"是 M1 的估计，后来加进引擎内 LLM 循环（1,155 行：
dispatcher_llm 665 + llm_stream 360 + llm_protocol 130）与 114 个工具的实现，已经超了。
**不要为了凑这个数字拆文件**：拆不减少耦合，只会把 include 路径变长（先例见
`tools/builtin/input/` 的注释）。真要控规模，先删工具，别挪行。

## 目录分层（layer 越小越底层，只能依赖更小的 layer）

```
agenthost/
├── config.py          # SCons 入口：can_build() / configure()
├── SCsub              # 源文件收集
├── register_types.cpp # 引擎初始化钩子 + 模块注册
├── metrics/      L1   固定桶直方图、计数器（无依赖，可单测）
├── protocol/     L2   JSON-RPC 编解码、分帧、错误码
├── handle/       L2   ObjectID ↔ 整数句柄、租约
├── undo/         L2   UndoTransaction 包装
├── event/        L2   事件采集与推送
├── io/           L2   TCP/WS 监听、IO 线程
├── dispatch/     L2   工具注册表、分发、批处理、取消
├── tools/        L3   参数校验 + 能力位第三层校验
│   └── builtin/  L3   各命名空间的工具实现
└── runtime/      L4   Engine 单例、每帧钩子、线程启动
```

**依赖方向是硬约束**，由 `tools/check-layout.py` 扫 `#include` 强制检查。
例如 `protocol/` 不许 `#include` `tools/`——协议层不该知道有哪些工具。

## 三个线程（详见 [../../docs/04](../../docs/04-architecture.md)）

| 线程 | 干什么 | 绝不干什么 |
|---|---|---|
| 引擎主线程 | 所有触碰 `Node`/`Resource`/`SceneTree` 的操作 | 阻塞等待、读 socket |
| IO 线程 | 收字节、解帧、解析 JSON、写响应队列 | 触碰任何 `Object` |
| 引擎工作线程池 | 长任务（重导入、遍历大场景） | 碰 `Node`，只能碰主线程排队后的结果 |

跨线程只通过两个队列：**请求队列**（IO → 主线程）和**响应队列**（任意 → IO）。

## 一个工具调用的路径

```
WS 字节 → io/ 收帧 → protocol/ 解码 → dispatch/ 查表
       → 切主线程 → tools/builtin/ 校验+执行 → undo/ 记录逆操作
       → protocol/ 编码 → io/ 写回
```

## 加一个工具（5 步）

1. 在 [../../../specs/tools/](../../../specs/tools/README.md) 里定义（先定义，后实现）
2. 在 `tools/builtin/<namespace>/` 加 handler；`register_builtin_tools.cpp` 加一行注册
3. 改状态的工具：在 `undo/` 里补逆操作
4. 在 `tests/integration/` 加一条真机断言（C++ 没有单测框架，`tests/unit/` 不存在）
5. `python tools/check-layout.py` + 重新编译 + 真调一次

## 严禁

- ❌ `#include "editor/..."` 只允许出现在 `undo/`、`ui/`、`runtime/`、`event/`、
  `tools/builtin/`（其中 `tools/builtin/scene/` 更严：它自己也禁止 editor）。
  其余目录的 `forbidden` 里都写着 `editor`，出现即 error——由 `check-layout.py`
  规则 4 真检查，不是口头约定
- ❌ 在热路径上用 `Variant`/`String` 的隐式转换（见 [../../docs/08](../../docs/08-performance.md)）
- ❌ 在 `protocol/`、`handle/`、`metrics/` 里出现 `Node*`、`SceneTree*`
- ❌ 自己维护一套"对象已死亡"的代际表——`ObjectID` 已经带了 validator
- ❌ 新增第三方依赖（先看 `engine/godot/thirdparty/`）

## 目录现状（2026-11-29）

| 目录 | 内容 | layer |
|---|---|---|
| `metrics/` | 固定桶直方图与计数器，零引擎依赖 | 1 |
| `scene_util/` | 节点 → 逻辑路径的纯函数，undo 与 tools 共用 | 1 |
| `protocol/` | JSON-RPC 编解码、错误码（`errors.gen.h` 是生成物） | 2 |
| `handle/` | `ObjectID` ↔ 整数句柄、租约 | 2 |
| `undo/` | `UndoTransaction` 包装、dry_run | 2 |
| `event/` | 事件采集、日志、任务队列 | 2 |
| `io/` | TCP/WS 监听与 IO 线程 | 2 |
| `dispatch/` | 注册表、分发、批处理、取消、快路径、引擎内 LLM 循环 | 2 |
| `tools/builtin/` | 114 个工具的实现，按命名空间分组（scene+animation+tilemap / resource+material / runtime+audio / editor_ui / input / logs / script） | 3 |
| `runtime/` | `AgentHost` 单例：命令行开关、每帧泵、配置落盘 | 4 |
| `ui/` | 编辑器停靠面板（只渲染快照，不认识后端） | 4 |

根目录另有四个引导文件：`register_types.h/.cpp`（模块初始化）、`config.py`（SCons 入口）、
`SCsub`（源文件收集，**不是递归 glob**，新增目录要显式加一行）。

## 为什么不做成 GDExtension

见 [../../../adr/0002](../../adr/0002-gdextension-vs-module.md)：GDExtension 的导出面里
没有 `EditorUndoRedoManager::create_action`，也没有 `EditorInterface`。
拿不到撤销权，agent 就不敢改场景。
