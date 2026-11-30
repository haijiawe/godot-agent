# 19 — 薄插件原型：能做什么，差在哪

> 目的不是证明"插件也能干"，而是把"深 fork 到底比插件多拿了什么"变成可运行的对照。
> 原型在 [`examples/plugin-prototype/`](../examples/plugin-prototype/README.md)，
> 2026-11-30 在真引擎上跑通（`PLUGIN_PROBE_PASS`，退出码 0）。

## 1. 原型做了什么

一个 `EditorPlugin`（GDScript，235 行），不碰引擎内部对象，只当 WebSocket 客户端：

| 步骤 | 请求 | 断言 |
|---|---|---|
| 1 | `agent.hello`，请求 `scene.read` / `scene.write` / `editor.scene` / `editor.undo` | 四个能力位全部出现在 `capabilities`；`missing=[]` |
| 2 | `tools.call editor.scene.open {path:"res://main.tscn"}` | `ok=true`，场景成为 edited scene |
| 3 | `tools.call scene.node.create {type:"Node3D",name:"PluginProbe"}`，信封 `dry_run:true` | `dry_run=true`、`undo_seq=null`、结果有 `steps` |
| 4 | `tools.call scene.node.find {name:"PluginProbe"}` | `count=0`：预演没有改状态 |

真机输出（`--agent-write`，只请求 4 个能力位，所以 `tool_count=19`；全量写档是 60）：

```text
[plugin-probe] enabled port=4331 quit_on_done=true
[plugin-probe] connecting ws://127.0.0.1:4331/agent
[plugin-probe] hello capabilities=4 tool_count=19 missing=[]
[plugin-probe] scene opened；等 0.3s 再 dry_run
[plugin-probe] dry_run ok action=[agent] 新建 Node3D steps=5 undo_seq=null
[plugin-probe] PASS：能力位齐全，dry_run 未改状态，undo_seq=null
PLUGIN_PROBE_PASS
```

`--probe-quit` 让插件打印结果后 `get_tree().quit(0/1)`，脚本才能用退出码判定；
不带它时插件留在编辑器里，只在 Output 打印。

## 2. 插件替代不了 fork 的四件事

| 能力 | 深 fork | 插件 | 差在哪 |
|---|---|---|---|
| 新增工具并进 `tools.list` | 注册 `ToolDef`、写 `specs/tools/*.toml` | **做不到** | 插件没有工具注册表；只能调已有工具 |
| 能力位/启动档裁剪 | dispatcher 在握手时按启动档授予，未授予的工具不可见 | **只能观察** | 插件拿不到 dispatcher，也改不了 `Session.capabilities` |
| 一个 `tools.call` = 一个 UndoRedo action | 工具内 `create_action` + do/undo 成对提交 | 只能自己 `create_action`，不能和 dispatcher 的事务合并 | 跨工具的一次 Ctrl+Z、失败回滚、`undo_seq` 都没有 |
| 服务端 `dry_run` | dispatcher 在信封层统一分叉，工具提供计划 | 只能**请求** `dry_run:true`，自己实现不了 | 插件若自己预演，等于把每个工具的计划逻辑复制一遍 |
| 事件/任务帧预算 | `EventHub` + `TaskQueue` 按 4 ms/帧分片 | 收得到通知，控制不了预算/丢弃 | 大任务会卡编辑器 |
| 游戏进程 | 同一模块在 `--editor` 与游戏进程都能跑 | 编辑器插件，导出后不运行 | 运行时能力必须 fork |
| 安装成本 | 自建二进制、上不了 AssetLib | 标准 addon，装进任意项目 | **插件唯一优势** |

结论：**插件适合当 UI/面板/外部编排的入口；工具面、能力位、事务、预演四件必须住在引擎内。**
这个原型证明"插件当客户端"是通的，也把"替代 fork"的差距量成了上表，而不是一句"胶水不够"。

## 3. 这个原型刻意不做的

- 不做 dock/按钮：UI 与本次结论无关，加了只会让人以为"插件能替代编辑器面板"。
- 不直接访问 `AgentHost` 单例：那样测到的不是外部客户端能拿到的能力位/信封。
- 不实现任何工具的"本地版"：那正是上表第 1、4 行要证明做不到的事。
- 不在导出游戏里跑：`EditorPlugin` 只在编辑器加载，这是 Godot 的硬边界。

## 4. 复现

```powershell
& $exe --headless --editor `
  --path examples\plugin-prototype `
  --agent-port 4331 --agent-token dev --agent-write --probe-quit
```

日志里找 `PLUGIN_PROBE_PASS`，退出码 0。若 `missing` 非空，先确认启动参数有
`--agent-write`；若连接关闭，确认 `--agent-port` 与插件解析到的端口一致
（插件读的是命令行里的 `--agent-port`，默认 4141）。
