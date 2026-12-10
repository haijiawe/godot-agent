# G122 LLM 网络线程

> 状态：**完成（本机真机验收）**。LLM 的 HTTP/SSE 读取与解析已从编辑器主线程移到 `LlmStream` 自己的 worker 线程；主线程只取增量、看状态，不再逐帧推进网络。

## 1. 问题

G114 做到了每会话一个 `LlmAgent`，后台会话可以并行；但每个 `LlmStream` 仍是主线程 `poll()` 推进：连接、TLS 握手、读写、SSE 拆行都在主线程。模型端点慢或网络抖动时，编辑器帧会跟着卡，所谓“并行”只是多个状态机轮流占用同一主线程。

## 2. 实现

### 2.1 线程与所有权

`engine/modules/agent/llm/llm_stream.h/.cpp`：

- 新增 `Thread thread`、`std::atomic<bool> cancel_requested`、`std::recursive_mutex state_mutex`。
- `begin()` 校验 URL、创建 `HTTPClient`、`connect_to_host()`，初始化请求/超时/增量缓冲后启动 worker。
- worker 执行 `_run()`：只要 phase 仍活跃且未取消，就调用 `_poll_once()`，每步后 `sleep_for(1ms)`。
- `_poll_once()` 是原主线程 `poll()` 的主体，整体持有 `state_mutex`；连接、发请求、读 SSE、拆行、累积增量都在这里完成。
- `poll()` 只做线程回收：worker 已结束才 `wait_to_finish()`，否则立即返回。
- `cancel()` 先置取消标志，再 `wait_to_finish()`，最后在锁内关闭并释放 `HTTPClient`、清空缓冲。
- `get_phase/is_active/get_http_status/take_deltas` 全部加锁；`get_error()` 改为返回值拷贝，避免调用方拿到会被 worker 改写的引用。

### 2.2 线程亲和性

`HTTPClient` 在 `begin()` 里由主线程创建并 `connect_to_host()`；worker 启动后，轮询/读取/关闭只由 worker 进行，主线程不再访问。`cancel()` 必须 join worker 后才 `close()`。这是所有权移交，不是两个线程同时操作同一个 `HTTPClient`。

> 代码头注释曾写成“HTTPClient 只在 worker 线程里创建/轮询/关闭”，与 `begin()` 的实际行为不符；本轮回写为准确的“主线程创建 + worker 接管”。

### 2.3 语义变化

- `begin()` 返回 `OK` 仍表示“已排队开始连”，不是“已经成功”；连接失败会由 worker 把 phase 置为 `PHASE_FAILED`，错误在 `get_error()`/状态里读。
- 超时仍按 `begin()` 时刻计算，worker 每步检查 `deadline_usec`；主线程不再负责推进，因此不会因为面板不刷新而延长超时。
- 增量仍由调用方每帧 `take_deltas()` 消费；worker 只负责生产，不直接碰 UI。

## 3. 验收

构建：

```text
module_agent_enabled=yes，EXIT=0（38.52 s）
```

| 检查 | 结果 |
|---|---|
| `tests/g5_llm.py` | PASS（十个小任务、工具调用、坏工具、重试、usage） |
| `tests/g7_external.py` | PASS（外部桥 27 项） |
| `tests/g73_chat.py` | PASS（阶段一 93 项、阶段二 17 项；含后台并行/审批/取消） |
| `tests/g74_plan.py` | PASS（计划-执行-验证） |
| `tests/g6_workbench.py`（headless） | PASS（Workbench 全量 UI 断言） |
| `tools/check.py` | 117 tools / 12 capabilities / 131 Python files，OK |

G73 运行期间 mock HTTP server 打印过一次 `ConnectionAbortedError`，测试最终 PASS；这与 `cancel()` 关闭连接后服务端写端收到 RST 的现象一致，未单独加白名单掩盖。若后续出现偶发失败，优先查取消路径。

日志：`docs/evidence/g122/`。

## 4. 仍未完成

- 真实模型长流下的帧时间基线还没有单独做（G122 只证明功能回归不红；性能数字留给后续基准）。
- worker 数量没有上限：每个活跃 `LlmAgent` 一个线程，G114 的会话数就是上限；当前产品面最多 8 个外部连接 + 面板会话，未做线程池。
