<!-- dir
purpose: workspace 成员：一个 crate 一个关注点
owner: control-plane
layer: 4
depends: []
forbidden: []
file_types: [.toml, .rs, .md]
max_files: 15
-->
# crates/ — 控制面的 crate 集合

一个 crate 一件事。crate 之间只能按下面的方向依赖，**不许反向、不许循环**：

```
agentctl  ──▶  mcp  ──▶  client  ──▶  protocol
   │                        │
   └──────────▶ schema ◀────┘
```

| crate | 一句话 | 依赖 | 状态 |
|---|---|---|---|
| [`protocol`](protocol/README.md) | `specs/protocol.toml` 的 Rust 投影 | **无** | ✅ 已实现 |
| `client` | WS 连接、重连、批量、取消、结果聚合 | protocol | ⬜ 未开始 |
| `schema` | 读 `specs/tools/*.toml` 生成 JSON Schema | protocol | ⬜ 未开始 |
| `mcp` | 把工具面适配成 MCP | client, schema | ⬜ 未开始 |
| `agentctl` | 命令行：`agentctl list / call / ping` | client, mcp | ⬜ 未开始 |

## 为什么 protocol 必须零依赖

`protocol` 是唯一被其它四个 crate 依赖、又被"生成器"写入的 crate。它一旦引入第三方依赖，
就同时承担了两种失败模式：**生成物过期**和**依赖漂移**。两者混在一起时，构建失败的原因
很难判断。所以它的依赖表是空的，代价是错误响应要手写 JSON 转义（见
[`protocol/src/lib.rs`](protocol/src/lib.rs) 的 `escape_json`）。

## 加一个 crate 的步骤

1. `crates/<name>/Cargo.toml` + `src/lib.rs`；
2. 在 `control-plane/Cargo.toml` 的 `members` 里加一行；
3. 在 `specs/layout.toml` 登记 `control-plane/crates/<name>`（含 purpose/owner/layer/depends/forbidden）；
4. 写 `crates/<name>/README.md`，顶部 `<!-- dir ... -->` 头部块必须与 layout 逐字段一致；
5. `python tools/check-layout.py` 通过。