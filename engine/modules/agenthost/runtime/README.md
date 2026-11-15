<!--
dir
purpose: 生命周期挂载：Engine 单例、每帧钩子、编辑器初始化回调、线程启动
owner: engine
layer: 4
depends: [io, dispatch, undo, event, protocol, metrics]
forbidden: []
-->
# engine/modules/agenthost/runtime/ — 生命周期挂载点

## 放什么

- `AgentHost`：引擎里**唯一**的对外门面单例，通过 `Engine::add_singleton` 暴露给
  GDScript / 控制面。它持有配置项（是否启用、端口、协议版本）和自检统计。
- 将来（M1 起）：每帧钩子、IO 线程的启动与停止、编辑器初始化回调、
  `Engine::Singleton` 的注册时机。**所有"谁在什么时候被调"的判断都只写在这里。**

## 不放什么

- 不收字节、不开 socket（那是 `io/`）；不做 JSON 编解码（`protocol/`）；
  不实现工具（`tools/`）。
- 不 `#include` 任何 `editor/` 头文件。编辑器回调将来通过
  `EditorNode` 的钩子间接接入，而不是把运行时写成编辑器插件。
- 不在这里维护对象句柄表（`handle/` 的事）。

## 当前文件

| 文件 | 内容 |
|---|---|
| `agent_runtime.h` / `.cpp` | `AgentHost`：`enabled` / `listen_port` / `protocol_version` 三个属性，`get_stats()` 统计快照 |

骨架阶段刻意**不起线程、不监听端口**：`enabled` 默认 `false`，
开启后也只是一个标志位。这样"编进来但不用"与"没编这个模块"的行为完全一致。

## 谁依赖它

`register_types.cpp`（初始化/反初始化）、以及将来 `tools/`、`event/`
通过 `AgentHost::get_singleton()` 取门面。反向不允许：
本目录可以依赖 `io/`、`dispatch/`、`undo/`、`event/`、`protocol/`、`metrics/`，
但那些目录**不许**回头 `#include` 本目录（layer 4 是最高层）。