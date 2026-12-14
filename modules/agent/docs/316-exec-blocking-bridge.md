# 316 长命令不许把桥弄死

## 现场

真模型团队跑（`g296`）连续两次死在同一个地方：

```
APPROVE_MAIN exec.run
APPROVE_MAIN_RETRY timed out
SNAPSHOT_RETRY 1 cannot read from timed out object
...
RuntimeError: editor stopped answering the bridge
```

探针在等 `agent/ui_state`，连续 8 次拿不到回应就判定“编辑器死了”，然后整个回合作废。
引擎日志停在某一轮 `AGENT_STEP_ROUND`，之后再没有任何输出。

## 根因

`exec.run` 在**调用线程上忙等**子进程（`exec/exec_tools.cpp`）：

```cpp
while (process.is_running()) {
    if (p_ctx.is_cancelled()) { ... }
    if (now >= deadline) { ... }
    OS::get_singleton()->delay_usec(5000);
}
```

`timeout_sec` 上限 600 秒，而这条命令跑在编辑器主线程里。主线程被占住期间：

- `Main::iteration` 停了，`ExternalServer::poll()` 不再被调用；
- 于是桥这个 TCP server 一条请求都不回；
- 客户端无法区分“编辑器正在跑我的命令”和“编辑器崩了”。

顺带一个更隐蔽的后果：`ExternalServer` 的三条 IO 线程快路径（`tools/list`、
`agent/snapshot`、`workspace_read`）都以 `main_inflight == 0` 为闸门，主线程一忙，
快路径全部关闭，所有请求都堆在队列里等一个不会再来的帧。

## 修法

**主线程在自己的等待循环里继续服务只读探测请求。**

- `ExternalServer::poll(bool p_readonly)`：只读模式只处理
  `agent/ui_state`、`agent/stats`、`external/stats`、`ping`；队列里第一条不是这四类就
  原样留着，等真正的帧来取。处理一条就返回，保证等待循环几毫秒内回到自己手上。
- `AgentHost::poll_external_bridge_readonly()` 转发给它；`tool_exec_run` 的等待循环
  每 20 ms 调一次。
- 只读模式**不改 `main_inflight`**：这个请求是嵌在外层 `poll()` 的工具执行里的，
  标志属于外层，改动会让 IO 线程以为主线程空出来了。
- 只读模式**保存并恢复 `current_connection_id`**：`_send()` / `_send_error()` 都靠它
  决定响应发给谁。第一版没保存，结果 `exec.run` 的响应被发到了那个探测连接上，
  主连接等满 120 秒 socket 超时——A/B 时表现为“样本全绿但命令不返回”，
  是个只能靠实测才看得见的错。
- 等待超过 8 秒打一行 `AGENT_EXEC_SLOW elapsed_ms=… timeout_sec=… command=…`，
  让“这条命令到底跑了多久”留在日志里。

## 证据

新增 `tests/g330_exec_bridge.py` + `tests/fixtures/g330-exec-bridge`：一个编辑器，
两个独立连接。

- A 连接：`tools/call exec.run`，命令是 `powershell -NoProfile -Command "Start-Sleep -Seconds 6"`
  （沙箱受限令牌下 `ping` 直接报 `Unable to contact IP driver`，`timeout /t` 报
  `Input redirection is not supported`，所以只能用 powershell）。
- B 连接：每 150 ms 发一次 `agent/ui_state`，单次 3 秒超时，记录每条的真实延迟。

B 连接必须在 A 之前 `initialize`：`initialize` 不是只读方法，主线程忙的时候拿不到回应。

| 指标 | 回退修复 | 修复后 |
| --- | --- | --- |
| `exec.run` 阻塞时长 | 9219 ms | 9717 ms |
| 阻塞期间状态样本数 | 39 | 56 |
| 应答成功 | **0** | **56** |
| 最大延迟 | 3008 ms（首个样本超时） | **290 ms** |
| 失败样本 | 39 | 0 |

反向断言是真红：0 个成功样本、39 个无回应，错误原文是
`only 0 state samples answered while exec.run was running`。

## 回归

| 探针 | 结果 |
| --- | --- |
| `g330_exec_bridge` | PASS 19.0s |
| `g329_wait_budget` | PASS 6.9s |
| `g159_write_team` | PASS 7.1s |
| `g164_persistent_team` | PASS 12.5s |
| `g167_team_writes` | PASS 9.4s |
| `g94_scene_create_wait` | PASS 10.7s |

`tools/check.py`：7 步 OK（279 py）。全部 `-j 1` 单进程串行。

## 边界

- 修的是“桥不该假死”，不是“编辑器不该卡”。主线程仍会在命令运行期间停止画帧，
  10 分钟的 `timeout_sec` 依然是 10 分钟的窗口；下一步该做的是把 `exec.run` 变成
  异步任务（工具立刻返回 job_id，结果在下一次帧注入），那要动工具结果注入流程，
  本轮没做。
- 只放开四个只读方法。`tools/call` 一律不在此列：那会重入工具执行。
- 同一个洞还有别的入口：`playtest.run` 等运行时工具也在主线程等游戏进程，
  它们没有接上这个 pump。