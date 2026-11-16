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

## `get_stats()` 的形状（M4 起）

`AgentHost::get_stats()` 是**唯一**对外的统计出口：`engine.stats` 工具读它，
GDScript 侧也能 `AgentHost.get_stats()` 直接看。

| 键 | 内容 |
|---|---|
| `enabled` / `listening` / `listen_port` / `protocol_version` / `uptime_ms` | 基础状态 |
| `requests_total` / `errors_total` / `sessions` / `queued` / `tools` | dispatch 计数 |
| `io` | io 层计数子字典（`polls` / `frames_in` / `bytes_in` / `io_thread` …） |
| `metrics` | 延迟直方图子字典，见下 |

`metrics` 里有三份直方图，**每份都是同样的五个分位键**
（`count` / `p50_us` / `p95_us` / `p99_us` / `max_us`）：

| 子键 | 采样的是 | 用它回答 |
|---|---|---|
| `latency` | 一条请求从进 `_execute` 到出结果的端到端耗时（含排队） | "客户端感觉多快" |
| `frame_budget` | 每帧主线程被我们占用的时间（空转帧也采） | "我们有没有拖慢编辑器" |
| `tool_time` | 只有 `def->fn(ctx)` 那一段 | "哪个工具慢" |

为什么三者必须分开：`latency` 的 p99 高而 `tool_time` 的 p99 低，说明瓶颈在排队/
帧节奏（该上 IO 快路径），而不是工具实现（改工具没有用）。把三者混成一个数字会
让这两种完全不同的病因长得一样。

为什么放在 `metrics` 子字典而不是平铺：三份指标键名完全一样，平铺会互相覆盖；
加前缀又会变成 `latency_p50_us` 这种无法程序化遍历的形状。

`frame_budget` 额外保留一个 `samples` 键（历史叫法），值与 `count` 相同。

## `--agent-io-thread` 与 `--agent-write`

两个启动开关，都在 `_read_cmdline()` 里解析（**必须在 `memnew` 之前跑**，
否则构造时读不到，开关静默失效）：

- `--agent-write` 决定启动档（只读 7 个能力位 / 编辑器档 15 个）；
- `--agent-io-thread` 决定 `WSServer` 是否起 IO 线程。

`--agent-write` 只在启动时生效，不能在运行时切：能力位是握手的输入，中途改会让
已握手会话的 `tools.list` 与 `capabilities` 互相矛盾。

## 谁依赖它

`register_types.cpp`（初始化/反初始化）、以及将来 `tools/`、`event/`
通过 `AgentHost::get_singleton()` 取门面。反向不允许：
本目录可以依赖 `io/`、`dispatch/`、`undo/`、`event/`、`protocol/`、`metrics/`，
但那些目录**不许**回头 `#include` 本目录（layer 4 是最高层）。