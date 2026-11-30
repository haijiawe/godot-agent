<!--
dir
purpose: agentctl 的实现：子命令解析、表格式输出、错误码人读化
owner: control-plane
layer: 5
depends: [protocol, client]
forbidden: [mcp]
-->
# control-plane/crates/agentctl/src/ — 实现

## 文件规划

| 文件 | 职责 |
|---|---|
| `main.rs` | 入口：解析参数、dispatch 子命令、退出码 |
| `cli.rs` | 参数结构（不引第三方 parser，手写足够） |
| `render.rs` | 表格与 JSON 两种输出 |
| `explain.rs` | 错误码 → 人能读的说明（复用 `generated.rs` 的 name/message/hint/retry） |

## 两条输出纪律

1. **`--json` 必须原样**。不要"帮用户整理一下"——粘给我的东西要能直接当证据。
   排版只对默认（人读）模式负责。
2. **错误要分两类显示**：`-32700..-32603` 是协议错误（"你（或 agentctl）
   的请求格式错了"），`-32001..-32014` 是引擎业务错误（"引擎拒绝了这个操作"）。
   这两类的排查方向完全不同，混在一起显示等于让人从错的方向开始查。

## 退出码

| 码 | 含义 |
|---|---|
| 0 | 成功 |
| 1 | 引擎返回业务错误 |
| 2 | 连不上 / 握手失败 |
| 3 | 参数用法错误（agentctl 自己拒绝执行） |

`3` 与 `1/2` 分开，是为了让脚本能区分"我调错了"和"它出错了"。