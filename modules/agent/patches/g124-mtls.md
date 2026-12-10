# g124-mtls.patch

- **为什么必须改上游**：`TLSOptions::server()` 只接收服务端 key/cert，mbedtls 上下文在 `modules/mbedtls` 内部创建；`agenthost` 拿不到 `mbedtls_ssl_config`，无法要求客户端证书。应用层 token 不能替代 mTLS。
- **改了哪几处**：
  - `core/crypto/crypto.h/.cpp`：新增 `MODE_SERVER_MTLS`、`TLSOptions::server_mtls(key, cert, client_ca)`、`requires_client_auth()`；`is_server()` 同时认两种 server 模式。
  - `modules/mbedtls/tls_context_mbedtls.h/.cpp`：mTLS 时以 `MBEDTLS_SSL_VERIFY_REQUIRED` 建立服务端上下文，CA 链只信任传入的 client CA；持有 `client_cas` 并在 `clear()` 解锁；mTLS 监听把最高版本钉在 TLS 1.2，使客户端证书校验在 G124 的 TLS 1.2 用例上确定可验证（代价是 mTLS 不用 TLS 1.3）。
- **兼容性**：未使用 `server_mtls()` 的调用方行为不变；`server()` 仍是 `MODE_SERVER` + `VERIFY_NONE`。
- **上游修复后怎么撤**：若上游提供等价的 client-auth 参数，把 `ExternalServer::_configure_tls()` 切到上游 API，删除本补丁并重跑 `tests/g124_external_mtls.py` 与 G121/G7/G115。
- **验证**：`tests/g124_external_mtls.py` 真机 PASS；G121 单向 TLS 回归 PASS；G7/G115/G43/G13 不变。
