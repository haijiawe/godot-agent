# G135 外部桥远程绑定与鉴权门

## 目标

G121 做服务端 TLS，G124 做 mTLS 与证书热轮换，但外部桥始终写死监听 `127.0.0.1`，远程前端无法接入；同时“能连到端口”与“有资格调用工具”之间只隔一个应用层 token。G135 增加显式 bind 参数，并对非回环绑定设置强制安全门：**token ≥16 字符 + TLS cert/key**，mTLS 仍可选。

## 实现

- `ExternalServer::start(..., bind_address)` 新增最后一个参数，默认 `127.0.0.1`。
- 绑定地址先用 `IPAddress` 校验；非法地址直接 `AGENT_EXTERNAL_AUTH_ERROR invalid bind address`。
- 回环判定只认 `127.0.0.1` 和 `::1`。其他地址（包括 `127.0.0.2`、`0.0.0.0`、局域网 IP、IPv6）都按远程处理：
  - token 长度小于 16：`AGENT_EXTERNAL_AUTH_ERROR remote bind requires a token of at least 16 characters`；
  - 没有 TLS cert/key：`AGENT_EXTERNAL_AUTH_ERROR remote bind requires TLS cert and key`；
  - 通过后仍由 `initialize` 校验 token；配置了 `--agent-external-tls-client-ca` 时，新连接还必须提交受信客户端证书。
- `_io_main` 的 `TCPServer::listen` 改用 `bind_address`。
- 启动日志追加 `bind=...`；`agent/stats.external` 新增 `bind`、`remote`、`remote_auth`（回环为 `none`，远程为 `token_tls`；mTLS 仍由既有 `mtls` 字段表达）。
- 新增 CLI：`--agent-external-bind=127.0.0.1`。

默认行为不变：不给 bind 时仍是回环明文，只靠 token；想把编辑器桥暴露到局域网/公网，必须显式写 bind，并同时准备 token 与 TLS。

## 验收

`tests/g135_external_remote.py` 用真机、真 TLS 和 G124 测试证书：

| 场景 | 断言 |
|---|---|
| 正向：bind `127.0.0.2` + 32 字符 token + server cert/key + client CA | 日志 `AGENT_EXTERNAL_LISTENING ... bind=127.0.0.2 tls=1 mtls=1`；TLS 1.2 客户端证书连接成功；`initialize`、`tools/list`、`workspace.read` 通过；`agent/stats.external` 的 `bind=127.0.0.2`、`remote=true`、`remote_auth=token_tls`、`tls=true`、`mtls=true` |
| 反例：同 bind + TLS，但不给 token | `AGENT_EXTERNAL_AUTH_ERROR remote bind requires a token`，`AGENT_EXTERNAL_LISTEN_FAILED`，没有 `AGENT_EXTERNAL_LISTENING` |
| 反例：同 bind + token，但不给 TLS cert/key | `AGENT_EXTERNAL_AUTH_ERROR remote bind requires TLS cert and key`，监听失败 |

`127.0.0.2` 在 127/8 回环段内，不会触发防火墙暴露，但按“非 127.0.0.1”走远程安全门，因此能真实验证远程分支。

结果：`G135_REMOTE_AUTH=PASS`、`G135_RESULT=PASS`。回归：G7 明文外部桥、G121 单向 TLS、G124 mTLS 全 PASS；构建 `EXIT=0`。

## 边界

- 远程模式仍需应用层 `initialize` token；mTLS 不是 token 的替代，只增加传输层客户端身份。
- 没有 per-client token、权限范围、CRL/OCSP 或 token 轮换；G143 已补 per-client token 与运行中吊销/轮换（[149](149-g143-external-clients.md)），权限范围与 CRL/OCSP 仍未做。
- 非回环绑定不做 IP 白名单、限速外的访问控制；quota 仍是请求级配额。
- `0.0.0.0`/`::` 会监听所有接口，属于显式高风险配置；G135 只保证“没有 token + TLS 就不监听”，不替用户做网络规划。
- 证书仍只用于本机夹具，生产证书的签发、备份与过期策略不在本里程碑。

## 文件

- `engine/modules/agent/external/external_server.h/.cpp`：bind 参数、远程安全门、日志/stats。
- `engine/modules/agent/agent_host.h/.cpp`：`external_bind`、CLI 解析、启动参数与日志。
- `tests/g135_external_remote.py`。
- 证据：`docs/evidence/g135/`。
