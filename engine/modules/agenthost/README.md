<!--
dir
purpose: 引擎侧全部自有代码的唯一住所；SCons 自动发现的模块根
owner: engine
layer: 2
depends: [metrics]
forbidden: [core, scene, servers, editor]
-->
# engine/modules/agenthost/ — 引擎内的 agent 宿主

这是整个项目**唯一**写 C++ 的地方。目标 ≤ 20,000 行，实际应更少。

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
2. 在 `tools/builtin/<namespace>.cpp` 加 handler；`tools/` 下加注册
3. 改状态的工具：在 `undo/` 里补逆操作
4. 在 `tests/unit/` 加镜像路径的单测
5. `python tools/check-layout.py` + 重新编译 + 真调一次

## 严禁

- ❌ `#include` 任何 `editor/` 头文件（除了 `undo/`，它是唯一有编辑器依赖的目录）
- ❌ 在热路径上用 `Variant`/`String` 的隐式转换（见 [../../docs/08](../../docs/08-performance.md)）
- ❌ 在 `protocol/`、`handle/`、`metrics/` 里出现 `Node*`、`SceneTree*`
- ❌ 自己维护一套"对象已死亡"的代际表——`ObjectID` 已经带了 validator
- ❌ 新增第三方依赖（先看 `engine/godot/thirdparty/`）

## 现有文件（骨架阶段）

| 路径 | 内容 |
|---|---|
| `config.py` | SCons 入口：`can_build()` 恒真，`configure()` 为空 |
| `SCsub` | 逐个子目录收集 `.cpp`；新增源码目录必须显式加一行 |
| `register_types.h` / `.cpp` | SCENE 级 `GDREGISTER_CLASS(AgentHost)` 并挂到 `Engine` 单例 |
| `runtime/` | `AgentHost` 门面：配置属性 + `get_stats()`（layer 4） |
| `metrics/` | `agenthost::Histogram`：固定桶直方图，零引擎依赖（layer 1） |

上面分层图里的其余目录仍是 `layout.toml` 中的 `planned`，尚未创建。

## 为什么不做成 GDExtension

见 [../../../adr/0002](../../adr/0002-gdextension-vs-module.md)：GDExtension 的导出面里
没有 `EditorUndoRedoManager::create_action`，也没有 `EditorInterface`。
拿不到撤销权，agent 就不敢改场景。