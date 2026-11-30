<!--
dir
purpose: 最小 GDScript 编辑器插件原型：只做能力位核对与 tools.call 的 dry_run
owner: root
layer: 5
depends: []
forbidden: []
-->

# plugin-prototype — 薄插件能做什么、不能做什么

这是一个**可运行的** GDScript 编辑器插件，不是文档里的伪代码。它只做两件事：

1. `agent.hello` 请求 `scene.read` / `scene.write` / `editor.scene` / `editor.undo`，
   核对服务端**真的授予**了这些能力位，并打印 `tool_count`；
2. 用 `tools.call` 信封调 `scene.node.create` 且 `dry_run:true`，断言
   `dry_run == true`、`undo_seq == null`、结果里有 `steps`，随后
   `scene.node.find` 确认场景里**没有**多出 `PluginProbe`（预演没改状态）。

它连的是**同一个编辑器进程**里的 agent server（`ws://127.0.0.1:<agent-port>/agent`）。
这不是作弊：插件在 Godot 里能拿到的只有"外部 WebSocket 客户端"这一种身份，
拿不到 dispatcher 的内部对象；走真协议才能证明能力位与信封是真的。

## 跑

```powershell
# 需要带 agenthost 模块的引擎；--agent-write 才会授予写能力位
& $exe --headless --editor `
  --path examples\plugin-prototype `
  --agent-port 4331 --agent-token dev --agent-write `
  --probe-quit
```

预期输出（关键四行）：

```text
[plugin-probe] enabled port=4331 quit_on_done=true
[plugin-probe] hello capabilities=4 tool_count=19 missing=[]
[plugin-probe] scene opened；等 0.3s 再 dry_run
[plugin-probe] dry_run ok action=[agent] 新建 Node3D steps=5 undo_seq=null
[plugin-probe] PASS：能力位齐全，dry_run 未改状态，undo_seq=null
PLUGIN_PROBE_PASS
```

`--probe-quit` 让插件在打印结果后 `get_tree().quit(0/1)`，便于脚本判定。
不带它时插件留在编辑器里，只在 Output 打印。

## 结论：插件比 fork 少了什么

| 能力 | 深 fork（`engine/modules/agenthost`） | 这个插件 | 结论 |
|---|---|---|---|
| 新增工具、进 `tools.list` | 注册 `ToolDef` 即可 | **做不到**：只能调已有工具 | 工具面必须 fork |
| 能力位与启动档（只读/写/危险） | 进程级、握手时裁剪 | **只能观察**，不能授予/拒绝 | 安全边界必须 fork |
| `UndoRedo` 事务边界 | 一个 `tools.call` = 一个 action，do/undo 成对 | 只能自己 `create_action`，无法和 dispatcher 的 action 合并；跨工具的一次 Ctrl+Z 做不到 | 事务语义必须 fork |
| `dry_run` | dispatcher 在信封层统一处理，工具提供计划 | 作为客户端可以**请求**；自己实现不了服务端预演 | 预演必须 fork |
| 事件/任务切片 | `EventHub` + `TaskQueue` 帧预算 | 收得到通知，控制不了预算与丢弃 | 调度必须 fork |
| 安装成本 | 自建二进制、上不了 AssetLib | 标准 addon，装进任意项目 | 插件唯一优势 |
| 游戏进程 | 同一模块可用 | 编辑器插件，导出后不运行 | 运行时能力必须 fork |

一句话：**插件适合做 UI/面板/外部编排的入口；工具面、能力位、事务、预演这四件
必须住在引擎内。** 这个原型验证了"插件当客户端"这条路是通的，也量化了它到
"能替代 fork"之间差的是上面四行，不是一点胶水代码。
