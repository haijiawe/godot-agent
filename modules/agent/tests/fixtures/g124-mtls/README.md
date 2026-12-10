# G124 mTLS 测试证书

仅用于 `tests/g124_external_mtls.py`，**不要用于任何真实部署**。

| 文件 | 用途 |
|---|---|
| `ca.crt` / `ca.key` | 测试 CA，签发服务端与合法客户端证书 |
| `server-1.crt` / `.key` | 轮换前服务端证书，serial `0x1241`，SAN `localhost` / `127.0.0.1` |
| `server-2.crt` / `.key` | 轮换后服务端证书，serial `0x1242` |
| `client.crt` / `.key` | 由 `ca.crt` 签发的合法客户端证书 |
| `wrong-client.crt` / `.key` | 由 `other-ca.crt` 签发，用于验证错误 CA 被拒 |
| `other-ca.crt` / `.key` | 另一套测试 CA |

私钥只用于本机测试进程；证书有效期与 SAN 已按测试脚本断言固定。
