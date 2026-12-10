# G124 外部桥 mTLS 与证书热轮换

> 状态：**完成（本机真机验收）**。外部桥在 G121 服务端 TLS 之上增加客户端证书校验（mTLS），并支持不中断监听、不踢掉既有连接的证书/私钥热轮换。证书不合法或轮换失败时保留上一份凭据，桥继续可用。

## 1. 问题

G121 只做了服务端单向 TLS：客户端校验服务端证书，但服务端只靠 token 认客户端。token 一旦泄漏，任何能连到本机回环端口的进程都能调用工具；证书到期或私钥轮换也只能重启引擎。对需要长期运行、或本机还有其他用户/进程的桥，这是最后一条明显的传输层边界。

## 2. 实现

### 2.1 启动参数

```text
--agent-external-tls-cert=<server.crt>
--agent-external-tls-key=<server.key>
--agent-external-tls-client-ca=<client-ca.crt>   # 新增；给了就是 mTLS
```

- 只给 `client-ca`、不给 cert/key：`AGENT_EXTERNAL_LISTEN_FAILED`，桥不监听，引擎继续运行。
- 给 cert/key、不给 `client-ca`：保持 G121 的单向 TLS。
- 三个都给：新连接必须提交由该 CA 签发且链校验通过的客户端证书；无证书、错 CA 在握手阶段被拒，连接上不会出现任何 JSON 字节。过期证书走同一条链校验路径，G124 未单列过期用例。
- `AGENT_EXTERNAL_LISTENING` 追加 `mtls=1/0`；`agent/stats.external.mtls` 返回当前形态。

### 2.2 引擎补丁

Godot 4.8 的 `TLSOptions::server()` 只接收服务端 key/cert，没有客户端证书校验参数；`agenthost` 也拿不到 `mbedtls_ssl_config`。因此新增 `engine/patches/g124-mtls.patch`：

- `core/crypto`：`TLSOptions::server_mtls(key, cert, client_ca)` 与 `requires_client_auth()`，`is_server()` 同时认两种 server 模式。
- `modules/mbedtls`：mTLS 上下文用 `MBEDTLS_SSL_VERIFY_REQUIRED`，CA 链只信任传入的 client CA；`clear()` 解锁并释放持有的 `client_cas`。
- mTLS 监听把最高协议版本钉在 TLS 1.2。这样 G124 的客户端证书校验路径在 TLS 1.2 上被真机验证，不依赖 mbedtls 3.x 的 TLS 1.3 客户端证书行为；代价是 mTLS 连接不能用 TLS 1.3。

补丁的适用/撤销说明见 `engine/patches/g124-mtls.md`，应用命令见 `engine/patches/README.md`。未打补丁的 stock Godot 不能构建 G124。

### 2.3 连接与轮换

- `ExternalServer` 保存 cert/key/client-CA 路径与当前 `Ref<TLSOptions>`；`tls_mutex` 保护选项交换。
- 新连接 accept 时取当前 options 做 `StreamPeerTLS::accept_stream()`；握手完成前不解析 JSON。
- `agent/ui_command { "action": "reload_external_tls" }` 重新读取三个文件并构建新 options；成功才原子替换，失败保留旧 options 并回 `tls_reload_failed`。
- 轮换只影响**新连接**；已经握手的连接继续用旧会话，不会因为换证书被断开。测试在同一个客户端连接上先完成轮换，再继续调用 `workspace.read`。
- 损坏证书/私钥、只换一半文件、CA 读失败都走失败分支；桥仍用上一份证书服务新连接。

## 3. 验收

构建（`module_agent_enabled=yes`，强制重编 `core/crypto` 与 `modules/mbedtls`）：

```text
EXIT=0  SECONDS=30.11
Compiling modules\mbedtls\tls_context_mbedtls.cpp ...
Compiling core\crypto\crypto.cpp ...
Linking Program bin\godot.windows.editor.x86_64.exe ...
```

`tests/g124_external_mtls.py` 用 `tests/fixtures/g124-mtls/` 的测试证书真机跑：

| 阶段 | 断言 |
|---|---|
| 合法客户端 | 握手为 `TLSv1.2`、服务端证书 serial `0x1241`；token 初始化、`workspace.read`、`agent/stats.external.tls=true`、`mtls=true` |
| 无客户端证书 | 握手被拒，连接关闭 |
| 错 CA 客户端 | `wrong-client` 由另一套 CA 签发，握手被拒 |
| 轮换热轮换 | 覆盖 `server-1` 为 `server-2` 后调 `reload_external_tls` 返回 `ok`；原连接继续 `workspace.read`；新连接 serial `0x1242` |
| 损坏轮换 | 写入非证书内容后 reload 返回 `tls_reload_failed`；原连接仍可用；再连仍是 serial `0x1242` |
| 半配置 | 只给 `client-ca`、不给 cert/key，启动日志出现 `AGENT_EXTERNAL_LISTEN_FAILED` 且没有 `AGENT_EXTERNAL_LISTENING` |

结果：`G124_MTLS=PASS`、`G124_RESULT=PASS`。半配置失败的启动日志单独保存在 `docs/evidence/g124/half-config.log`。

回归（同一二进制）：

| 检查 | 结果 |
|---|---|
| G121 单向 TLS | PASS |
| G7 明文外部桥 | PASS |
| G115 多客户端 | 25/0 PASS |
| G43 事件流 | 15/0 PASS |
| G13 稳健性 | 14/0 PASS |
| G123 持久化配额 | PASS |
| G6 Workbench（headless） | PASS |
| `tools/check.py` | 117 tools / 12 capabilities / **132** Python files，OK |

日志：`docs/evidence/g124/`。

## 4. 边界

- 证书轮换是**按需调用**，没有文件监听；调用方需在换文件后显式 `reload_external_tls`。
- 没有 CRL/OCSP 与证书吊销；客户端证书到期只能靠换 CA 或重启。需要吊销时应在反向代理层做。
- 客户端证书身份没有映射到 bridge session/工具授权；token 仍是应用层鉴权，mTLS 只保证“连接对端持有某 CA 签发的证书”。
- mTLS 监听固定 TLS 1.2；如果将来要 TLS 1.3，需要先在引擎层证明客户端证书在 1.3 下不可跳过，再改补丁与测试。
- 测试证书只用于本机夹具，不能当生产凭据；生产证书的签发、权限、备份不在本里程碑范围。
- 引擎补丁属于 stock Godot 之外的改动；升级引擎时必须重新应用并跑 G124/G121。
