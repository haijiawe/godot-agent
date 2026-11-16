<!--
dir
purpose: 编辑器内 AgentHost 面板：端点档位、最近调用、事件流（只渲染快照）
owner: engine
layer: 4
depends: []
forbidden: [io]
-->
# engine/modules/agenthost/ui/ — 编辑器面板

在 Godot 编辑器里给 agent 一个看得见的位置：右下角一个 dock，显示三块内容。

**为什么要它。** 在这之前 agent 的全部存在感在一个 WebSocket 端口后面：用户在编辑器里
看不到任何迹象，只能开命令行 `agentctl hello` 才知道"它还在不在、刚才那三次调用为什么
失败"。这个面板把三件事搬进界面：

1. **端点与档位** —— 有没有在监听、127.0.0.1 的哪个端口、当前是只读/写入/危险/全通档。
2. **最近调用** —— 时间、工具名（`tools.call` 时显示被调工具而不是方法名）、ok 还是
   错误码，悬停能看到耗时与错误消息。
3. **事件流（合并前）** —— `EventHub::_enqueue` 收到的原始投递，**不是**订阅者视角的
   合并结果。要看"这一帧到底产生了什么"必须看这一份。

## 一条硬规矩：面板不认识后端

`agent_dock.cpp` 不 include `dispatch/` 或 `event/` 的任何头文件。它只接受一个
`Dictionary` 快照（`refresh(snapshot)`），键名见 `runtime/agent_runtime.cpp` 的
`_refresh_dock()`。这不是洁癖，是两个具体的好处：

- **改面板不会逼后端跟着改。** 增加一列、换一种排序，都在 ui/ 内部完成。
- **刷新频率与采集频率解耦。** 面板每 30 帧拉一次快照；后端采集是每帧的。UI 再慢也
  拖不慢 agent，反之 agent 再忙也只是让面板的数字跳一下。

所以 `depends` 是空的，`check-layout.py` 的规则 4 对它没有约束——它依赖的全是上游
（`editor/docks/editor_dock.h`、`scene/gui/*`）。

## 数据从哪来（各自的上限）

| 面板区块 | 来源 | 环形上限 | 滞后 |
| --- | --- | --- | --- |
| 最近调用 | `Dispatcher::get_recent_calls()`（`_execute_inner` 里唯一一处 `_record_call`） | 64 条 | 最多 30 帧（60fps 约 0.5 s） |
| 事件流 | `EventHub::get_recent_events()`（`_enqueue` 里记原始投递） | 64 条 | 同上 |
| 计数 | `Dispatcher` 的原子计数 + `EventHub::get_stats()` | — | 同上 |

面板只画最后 24 条（`kDockMaxRows`）。再多就是让人往回滚动——那不是"看得见"，那是又一个
日志窗口。

## 生命周期

- 建：`AgentHost::_ensure_dock()`，在编辑器里第一帧拿到 `EditorDockManager` 单例后
  `memnew` + `add_dock` + `make_visible()`。拿不到就等下一帧（我们在 SCENE 级构造，
  那时编辑器还没建好）。
- 刷新：`_on_process_frame` 每 30 帧调 `_refresh_dock()`，**在"是否在监听"早退之前**——
  没带 `--agent-port` 时面板恰恰要显示"未监听"。
- 销毁：面板**不持有** `AgentHost` 指针，所以 `AgentHost` 析构后它只是停止更新
  （显示最后一次快照），不会出现悬空访问；反过来用户关掉 dock 也不影响 agent。
- 只在编辑器构建里存在：整份实现包在 `#ifdef TOOLS_ENABLED` 里，template 构建编成空单元。

## 已知边界

- 面板显示的是"启动档"能力位数与实际登记的工具数（44），不是某个会话当下能看见多少。
  会话级可见性只有 `tools.list` 知道，面板不重复算一遍过滤。
- 事件流的 `brief` 是给人扫的一行摘要（`EventHub::_brief_for`），不是完整 payload；
  要完整参数请用 `agent.subscribe` 走正常订阅。
- 没有交互式控件（除了"复制地址"）：面板是只读的。真要下命令，走 MCP 客户端或 `agentctl`。