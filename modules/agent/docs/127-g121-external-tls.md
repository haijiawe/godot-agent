# G121 外部桥 TLS

> 状态：**完成（本机真机验收）**。外部 NDJSON 桥现在可以只监听 TLS；配置不完整或证书不可读时**拒绝启动桥**，不会静默退回明文。

## 1. 问题

G117 补了每连接 session 和 600/min 配额，但外部桥仍是明文 TCP。只要端口离开本机回环（或本机有其他用户/进程），token、工具参数和返回内容都可被嗅探或篡改。G117/G120 文档都把 TLS 列为剩余边界；本轮只补这一项。

## 2. 实现

### 2.1 开关

新增两个命令行参数，必须同时提供：

```text
--agent-external-tls-cert=<server.crt>
--agent-external-tls-key=<server.key>
```

- 只给其中一个、证书/私钥加载失败、构建未启用 TLS：`ExternalServer::start()` 返回 false，AgentHost 打印 `AGENT_EXTERNAL_LISTEN_FAILED`，桥端口不监听；引擎本身继续运行。
- 两个都不给：保持原明文行为，G7/G13/G43/G115 全部回归不变。
- `agent/stats` 的 `external.tls` 返回是否启用 TLS。

`AGENT_EXTERNAL_LISTENING` 行追加 `tls=1` / `tls=0`，便于启动脚本确认实际形态。

### 2.2 握手与连接

- `ExternalServer` 用 `TLSOptions::server(key, cert)` 持有服务端凭据；证书与私钥在主线程启动时加载，IO 线程只读。
- 新连接先 `StreamPeerTLS::accept_stream()`；握手期间该连接不参与 JSON 解析，`poll()` 推进握手，状态不是 `CONNECTED` 就丢弃。
- 握手完成后读写走 `StreamPeerTLS`；断开时先 `disconnect_from_stream()`，再断底层 `StreamPeerTCP`。
- 超过 8 个连接时，TLS 监听直接关闭多余 TCP 连接，不发送明文错误帧（TLS 客户端无法解析）。
- 明文监听仍保留原有的“bridge busy”错误帧。

## 3. 验收

测试用自签名 `localhost` 证书（`tests/fixtures/g121-tls/`，仅测试夹具）和 Python 标准库 `ssl`，开启证书链校验与主机名校验。

| 检查 | 结果 |
|---|---|
| 构建 `module_agent_enabled=yes` | EXIT=0（44.6 s） |
| `tools/check.py` | 117 tools / 12 capabilities / **130** Python files，OK |
| `tests/g121_external_tls.py` | **PASS**：TLS 1.2/1.3、证书校验、token、`tools/list`、`workspace.read`、`agent/stats.external.tls=true`、明文探测无字节、重连授权重置、半配置 fail-closed |
| G7 明文外部桥 | 27/0，PASS（未回归） |
| G115 多客户端 | 25/0，PASS（未回归） |
| G43 事件流 | 15/0，PASS（未回归） |
| G13 稳健性 | 14/0，PASS（未回归） |

说明：测试里的明文探测会故意向 TLS 端口发一段非 TLS 字节，mbedtls 因此打印黄线握手错误；断言以“客户端收不到任何字节、桥继续可用”为准，不以日志无错误为准。

日志：`docs/evidence/g121/`。

## 4. 后续边界

- 客户端证书（mTLS）与证书轮换已由 G124 补上：`server_mtls()` 引擎补丁、`--agent-external-tls-client-ca`、`reload_external_tls`，见 [130-g124-external-mtls.md](130-g124-external-mtls.md)。
- 本文件描述的单向 TLS 仍是未配置 client CA 时的默认形态；G121 的测试继续作为该形态的回归。

G122 已补 LLM 多线程（`docs/128`），G123 已补持久化配额（`docs/129`）；G121 当时列的三项现已全部完成。
