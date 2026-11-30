# ADR-0003 · JSON-RPC 2.0 over WebSocket

- **状态**：已接受
- **日期**：2026-11-16
- **影响范围**：协议层、控制面、所有工具的生命周期

## 背景

需要一个 wire protocol，满足：

1. **LLM/agent 友好**：能自描述、能批量、能报错、能被现有生态直接对接
2. **性能**：往返延迟低，大载荷（截图、二进制资源）不膨胀
3. **可演进**：加字段不破老客户端
4. **可调试**：人能用 `websocat` / 浏览器的 WS 面板看

候选：

| 方案 | 优点 | 缺点 |
|---|---|---|
| HTTP REST + SSE | 生态好、工具多 | 每请求一次 TCP/TLS 建连（或 keep-alive 下的队头阻塞）；长任务推送麻烦 |
| gRPC | 强类型、双向流、性能好 | 二进制 proto 不可人读；浏览器/LLM 生态支持差；无头调试痛苦；Godot 侧要引 protobuf（+体积） |
| 自定义二进制 + msgpack | 最快 | 调试地狱；每加字段两边都要改；LLM 无法直接读写 |
| **JSON-RPC 2.0 over WebSocket** | 标准、双向、批量、LLM 天生认识 | JSON 体积大；需自己搞二进制旁路 |
| MCP 原生（stdio JSON-RPC） | 直接对接 LLM 客户端 | 是**对 LLM 客户端的接口**，不是引擎与进程间的接口 |

## 决策

**双层：引擎侧用 JSON-RPC 2.0 over WebSocket；对 LLM 客户端用 MCP（stdio）。**

```
LLM 客户端 ──MCP(stdio)──▶ 控制面(Rust) ──JSON-RPC 2.0/WS──▶ 引擎模块
            (对外，标准)                    (对内，本项目协议)
```

**为什么两层而不是一层：**

- MCP 是给 LLM 的：它的工具模型（`tools/list`、`tools/call`）表达不了
  "撤销事务""场景树遍历""批量 + 取消"这些引擎概念。
- 引擎协议是给引擎的：它需要 batch、`$/cancel`、`$/progress`、二进制帧。
  把这些硬塞进 MCP 会让 MCP 客户端不兼容。

两层的边界很清晰：**控制面负责翻译，不做业务**。

## 为什么 JSON-RPC 2.0（而不是自己发明）

1. **批量是一等公民**（顶层数组）。这是减少往返的最重要手段（见 `docs/08` §4.1），
   而 HTTP 需要自己拼 multipart。
2. **双向**：服务端可主动发通知（事件推送），HTTP+SSE 也能但要维护两条连接。
3. **错误码分区**：`-32700..-32600` 是标准，`-32000..-32099` 留给自己。
   我们有 14 个业务错误码，正好落在保留区。
4. **LLM 认识它**：模型见过大量 JSON-RPC 语料，生成参数时出错率低。
5. **`jsonrpc: "2.0"` 字段**能在抓包时立刻区分协议版本。

## 为什么 WebSocket（而不是裸 TCP / HTTP）

| 需求 | 裸 TCP | HTTP+SSE | WS |
|---|---|---|---|
| 双向 | ✅ 但要自己分帧 | ⚠️ 两条连接 | ✅ |
| 分帧 | ❌ 自己写，易错 | ✅ | ✅ 协议自带 |
| 浏览器可调试 | ❌ | ✅ | ✅ DevTools 直接看 |
| 二进制载荷 | ✅ | ❌ 要 base64 | ✅ **原生二进制帧** |
| 穿代理 | ⚠️ | ✅ | ✅（HTTP Upgrade） |
| Godot 现成支持 | ❌ | ⚠️ | ✅ **`WebSocketPeer` 现成** |

最后一行的权重最大：Godot 已经有 `modules/websocket/`，含 `WebSocketPeer`
（`modules/websocket/websocket_peer.h:84` 有 `virtual Error accept_stream(const Ref<StreamPeer>&)=0`，
服务端可用），不需要引第三方库。

## 二进制旁路的必要性

纯 JSON 传输截图/网格/音频会 **+33%（base64）+ 一遍拷贝**。
所以协议允许**带外二进制帧**：

```
文本帧：{"jsonrpc":"2.0","id":7,"result":{"__bin__":"b_3f2a","len":1048576}}
二进制帧：<1 字节类型=0x01><8 字节 id><4 字节总长><4 字节块偏移><数据>
```

客户端收到 `__bin__` 引用后按 id 拼接二进制帧。**只有大载荷（>64 KB）走这条路**，
小载荷照旧内联（base64 更省一次往返）。

## 具体的协议形状（摘录）

```json
// 请求
{"jsonrpc":"2.0","id":1,"method":"scene.node.set",
 "params":{"handle":2345678,"properties":{"position":[0,2,0]}}}

// 成功
{"jsonrpc":"2.0","id":1,"result":{"ok":true,"undo_seq":8812,"ms":1.4}}

// 失败（业务错误带可执行的 hint）
{"jsonrpc":"2.0","id":1,
 "error":{"code":-32006,"message":"stale_handle",
          "data":{"hint":"对象已被释放；用 scene.tree.get 重新取 handle",
                  "handle":2345678}}}

// 通知（事件推送，无 id）
{"jsonrpc":"2.0","method":"scene.changed",
 "params":{"added":[2345679],"removed":[],"seq":77}}
```

完整定义在 `docs/05-protocol.md` 与 `specs/protocol.toml`（代码从后者生成）。

## 错误码分区

| 区间 | 用途 |
|---|---|
| `-32700` parse error | JSON 结构错 |
| `-32600` invalid request | 缺 `jsonrpc`/`method` |
| `-32601` method not found | 工具不存在 |
| `-32602` invalid params | 参数类型/必填错（`data.schema` 给期望） |
| `-32603` internal error | 引擎内部失败（不该出现） |
| **`-32001`..`-32014`** | **本项目业务错误**（14 个，见 `docs/05`） |

`-32003 capability_denied`、`-32005`、`-32006 stale_handle`、`-32008 path_denied`、
`-32011 precondition_failed`、`-32012 confirmation_required` 都是这一层。

## 后果

**好的：**
- 标准协议 → 现成客户端库、现成调试工具、LLM 友好
- 批量 → 减少 63 次往返（最大性能收益来源）
- WS + Godot 内置支持 → 不引第三方网络库
- 事件推送 → 免轮询
- 二进制旁路 → 大载荷不膨胀

**坏的 / 要承担的：**
- JSON 解析成本（Godot 的 `JSON` 类走 `char32_t` + `Variant`，实测偏慢）。
  → 对策：M2 测；若 `dispatch` 超预算，换轻量解析器或对热点用 msgpack 旁路。
- 协议无 schema 强约束 → 需要我们自己生成 + 校验。
  → 对策：`specs/protocol.toml` 是唯一来源，两侧代码生成，CI 校验漂移。
- 手搓 WS 服务端握手的风险。
  → 对策：优先用 `WebSocketPeer::accept_stream`；自制握手写固定向量单测。
- 大载荷两段式（先文本再二进制）多一次往返。
  → 对策：只在 >64 KB 时用；小载荷内联 base64。
- 版本演进要靠字段而非类型。（`docs/05` 有版本化纪律：只加不改，`protocol_version` 单调递增）

## 备选方案与否决理由

| 方案 | 为何不选 |
|---|---|
| **gRPC** | Godot 侧要引 protobuf/protoc（体积 + 构建复杂度）；二进制不可人读，调试成本高；LLM 生态弱。性能收益在本机进程间通信场景下不显著（瓶颈不在序列化） |
| **纯 HTTP REST** | 无双向无批量；每请求开销高；长任务与事件推送别扭 |
| **自己发明二进制协议** | 调试地狱；每加一个字段两边都要改；agent 无法自省 |
| **直接用 MCP 作为引擎协议** | MCP 的工具模型表达不了撤销/遍历/批量取消；且会把引擎耦合到某个 MCP 版本的实现细节 |
| **裸 TCP + 自定义分帧** | 重新实现 WS 已解决的分帧/掩码/心跳；浏览器不可调试 |

## 相关

- `docs/05-protocol.md` — 完整协议（16 节）
- `specs/protocol.toml` — 机器可读定义
- `docs/08-performance.md` — 为什么"减少往返"最重要
- ADR-0004 — 为什么控制面是 Rust（MCP 适配放在那里）