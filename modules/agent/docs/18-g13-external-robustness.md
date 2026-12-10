# 18 · G13：外部桥稳健性（非阻塞写回、慢客户端与半包边界）

> 状态：**G13 代码、真机测试完成**。G12 把外部桥改成真实 IO 线程后，仍有一个边界没有收口：`put_data` 是阻塞写，慢读客户端可以把 IO 线程卡在 socket 写回里，`stop()` 也会跟着卡住；第二个客户端连接会静默清掉第一个客户端的队列；`get_partial_data` 返回不足 `available` 时，旧代码还会把临时缓冲区的尾部一起追加进 NDJSON。G13 只修这些边界，不扩 animation/tilemap/audio 域，也不把桥改成多客户端。

## 1. 问题与证据

| 现象 | 根因 | 修法 |
|---|---|---|
| 慢读客户端不读响应时，IO 线程可能长期停在写回；停止时 `wait_to_finish()` 也可能不返回 | 写回使用 `StreamPeerTCP::put_data()`（内部 `write(..., p_block=true)`），发送缓冲区满时阻塞 | 改为 `put_partial_data()` + 每连接待发字节队列；`ERR_BUSY` / `sent==0` 只记一次 `write_busy`，下一轮再试 |
| 第二个客户端连接会清空第一个客户端的请求/响应 | 新连接分支直接 `requests.clear()/responses.clear()` | 单客户端策略显式化：已有连接时新连接收到 `-32000 bridge busy: one client at a time`，第一个客户端保持不变 |
| 第二个客户端只看到 RST，看不到 busy 错误 | 关闭带未读数据的 socket 在 Windows 上会变成 reset | 拒绝前先 `poll()` + `get_partial_data()` 排掉已到达的握手字节；写错误后不立刻关闭，保留最多 2 秒让客户端读完并自行关闭，IO 循环继续排空迟到字节 |
| 响应可能被截断或解析出垃圾 | `get_available_bytes()` 大于实际 `received` 时，旧代码 `incoming.append_array(chunk)` 追加了整个 `available` 长度 | 收到后按 `received` 收缩 `chunk`，再追加 |
| 慢客户端可让待发队列无限增长 | 没有输出上限 | 待发字节超过 8 MiB 时断开该客户端，`slow_client_disconnects` +1；客户端可重连 |
| 请求队列没有上限 | 主线程每帧只处理约 4 ms，突发请求可堆积 | 请求队列上限 1024；超出时回 `-32000 request queue full; retry later`，`input_backpressure` +1 |

## 2. 改动

`engine/modules/agent/external/external_server.{h,cpp}`：

- IO 线程维护 `incoming`（按字节 NDJSON 缓冲）、`outgoing`（待发 UTF-8 字节）、`outgoing_offset`；
- 响应从主线程队列取出后只追加到 `outgoing`，不再直接写 socket；
- 每个 IO 循环最多调用一次 `put_partial_data()`，`ERR_BUSY` 或 `sent==0` 时保留剩余字节，下一轮继续；
- 待发队列超过 64 KiB 时压缩已消费前缀，避免长期运行后缓冲区只增不减；
- 待发字节超过 8 MiB、写回返回非 `OK` 时断开当前客户端，保留进程与监听 socket；
- 新连接只有在没有活动客户端时才被接受；已有客户端时新连接被明确拒绝并进入 `rejected_peers`，错误写完后最多保留 2 秒，IO 循环排空迟到字节后再关闭，当前客户端队列不清空；
- 4 MiB 入站上限、1024 请求队列上限、8 MiB 出站上限都是常量，硬编码在 `external_server.cpp` 的匿名命名空间；
- IO 线程仍然不碰 `EditorInterface`、`UndoRedo`、`SceneTree`、`ToolRegistry`。

`external/stats` 新增字段：

```text
write_busy, pending_output_bytes,
input_backpressure, rejected_connections, slow_client_disconnects
```

原有 `write_us_total/max`、`bytes_in/out`、`parse_us_*`、`queue_wait_us_*`、`dispatch_us_*`、`serialize_us_*` 保留。统计是进程累计值，不随连接重置。

## 3. 验证

新增 `tests/g13_external_robust.py`，真机 14 项：

| 组 | 断言 |
|---|---|
| stats | G13 字段齐全、监听中、初始 parse_errors=0 |
| 第二客户端 | 返回 `-32000` 且 message 含 `busy`；第一个客户端还能继续 `scene.query`；`rejected_connections>=1` |
| 慢读 | 240 个 `tools/list` 不读响应，2 s 后 `write_busy>0`；`slow_client_disconnects=0`；`bytes_out>0`；最终能读到 stats |
| 输出上限 | 500 个 100 节点 `scene.query`（约 20 KiB/响应）不读，3 s 后 `slow_client_disconnects>=1`；重连后 stats 可读 |
| 入站上限 | 4 MiB + 1 KiB 的单行请求回 `-32700 request exceeds 4 MiB`；同一连接随后 `ping` 仍成功 |

同构建回归：

| 套件 | 结果 |
|---|---|
| `tests/g13_external_robust.py` | **14 PASS / 0 FAIL** |
| `tests/g12_compact.py` | 20 PASS / 0 FAIL |
| `tests/g11_workflow.py` | 44 PASS / 0 FAIL |
| `tests/g10_task_verify.py` / `g9_task_loop.py` / `g8_editor_task.py` / `g7_external.py` | PASS |
| `tools/check.py` | 28 工具 / 12 能力位 / 20 个 Python 文件，OK |
| `tools/gen-tool-specs.py --check` | OK |

构建：`%TEMP%\g13-build-4.log`，`BUILD_EXIT=0`，14.38 s；命令仍是 `module_agenthost_enabled=no module_agent_enabled=yes`。

## 4. 边界

- **单客户端是设计选择，不是遗漏**：编辑器只有一个当前场景和一条 Undo/Redo 历史，多客户端会引入“谁拥有写序列”的产品问题；G13 只保证第二个连接得到明确错误，不假装支持并发客户端。
- **慢读测试是应用层证据**：`write_busy>0` 证明 IO 线程没有阻塞在 `put_data`；没有测 OS 发送缓冲区大小、Nagle/延迟 ACK、跨公网 RTT。
- **输出上限只验证了 8 MiB 待发**：没有测 8 MiB 边界前后的精确字节、没有测客户端半关闭（`shutdown(SHUT_WR)`）后的行为。
- **入站上限没有做逐字节分片**：4 MiB 超限用一次 `sendall`，半包/UTF-8 跨分片由 `tests/g12_compact.py` 覆盖。
- **统计是累计值**：`write_busy` 包含启动阶段和所有连接；不能把它当作当前连接的健康度。
- 没有做多客户端、1000+ 节点、冷启动、内存和长会话测试；这些仍属于后续规模验证。
