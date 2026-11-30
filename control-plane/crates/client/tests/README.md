<!-- dir
purpose: 端到端用例：跑在假服务端上的协议行为
owner: control-plane
layer: 3
depends: []
forbidden: [mcp, agentctl]
file_types: [.rs, .md]
max_files: 10
-->
# client/tests — 不连真引擎的端到端用例

`client_integration.rs` 里的每一条都通过 `agenthost_client::testing::FakeServer` 走真实 socket：
监听本地端口、真握手、真发帧。所以它验证的是"和真引擎通信时会遇到的行为"，而不是对着 mock 断言。

覆盖的东西（19 条）：

| 组 | 验证什么 |
|---|---|
| 握手 | hello 的字段形状、`ServerInfo` 解析、缺字段兜底、未握手时本地拦下并拒绝发包 |
| 分片 | 假服务端把每条响应都拆成两帧时，客户端仍能拼出完整 JSON |
| 批量 | 顺序执行、逐条成败、返回顺序与输入一致、超过 64 条本地拒绝 |
| 错误码 | 已知码映射成 `ErrorCode`、未知码原样保留、`stale_handle` 不当可重试 |
| 通知 | 等响应期间收到的事件进队列而不是被丢掉 |
| 超时 | 服务端装死时按给定超时返回、迟到响应进 stale 而不当协议错误 |
| 连接失败 | 403 一次就放弃、连接被拒按策略退避且次数封顶 |

为什么不用真引擎：真引擎要 150 MB 二进制、要图形环境、启动要几秒，而且它测的是"引擎侧正确性"（那是 `tests/integration/` 的 Python 那套）。这里只需要协议对端，假服务端够用且能在无显卡的 CI 上跑。

新增用例时优先加"对端不正常"的场景——正常路径一两条就够，出问题的都是异常路径。