# 335 — `exec.run` 的 spawn 搬离主线程

日期：2026-12-15
前置：`docs/316`（长命令不许把桥弄死）、`docs/334`（外置桥背压），HEAD `16b16798`

## 现场

`g330_exec_bridge` 时红时绿：连续跑三次，两次 PASS，第三次
`G330_EXEC_MS=57378`、`OK_SAMPLES=0`、`FAILED_SAMPLES=18` —— 6 秒的命令跑了 57 秒，
期间另一条连接上每 150 ms 一次的 `agent/ui_state` **一条都没答**。
同一台机器上还抓到一个更极端的：3 秒命令 >120 秒没有回复，客户端 socket 超时。

用 `%TEMP%` 里的 `engine.log` 加 `fprintf(stderr)` 打点（stdout 会被缓冲吞掉）逐段定位：

| 观测 | 值 | 说明 |
| --- | --- | --- |
| 宿主包装层 `elapsed_ms` | 49257 | 包住工具调用的总耗时 |
| 工具自己算的 `duration_ms` | 295 | 命令真的只跑了 0.3 秒 |
| `AGENT_EXEC_SLOW` | 从来没打 | 说明等待循环压根没进去 |

也就是说，慢的不是“子进程跑得久”，而是**进入等待循环之前的 `sandbox_spawn`**。
它对一次 `cmd /c cmd /c …` 的调用本该是毫秒级，但这个后端里要做 AppContainer SID 派生
+ 给暂存目录授 ACL，偶发几十秒。这段时间主线程完全被 Win32 调用占住：
不画帧、不泵桥、`timeout_sec` 也没机会判定 —— 所谓“死编辑器”和“忙编辑器”又分不出来了。

## 修法

**把 spawn 和等待子进程都搬到工作线程，主线程只做三件事：泵桥、看时限、收结果。**

`exec/exec_tools.cpp`：

- 新增 `ExecRunJob`：策略、暂存目录、可执行文件、argv、`SandboxProcess`，加三个
  `std::atomic<bool>`（`spawned` / `finished` / `abort`）。
- `_exec_run_worker()`：`sandbox_spawn` → 记 `enforcement` → `spawned=true` →
  轮询 `process.is_running()` 直到退出或被 `abort` → `finished=true`。
- 主线程：`worker.start()` 后循环等 `finished`，每 20 ms 调一次
  `poll_external_bridge_readonly()`（docs/316 的只读泵原样保留），同时：
  - `spawned` 之后按 `timeout_sec` 到期判定 `timed_out` 并 `kill()`；
  - `spawned` 之前给 120 秒的宽容期，超了报 `sandbox_stalled` 并放弃（打 `ERR_PRINT`），
    不让一个永不返回的 spawn 把编辑器钉死；
  - 8 秒后照旧打 `AGENT_EXEC_SLOW`，多带一个 `spawned=` 字段。
- 取消路径同样从这里 `abort` + `kill()`。
- 收尾仍是原来的语义：等 200×5 ms 回收 → `exit_code()` → `close()` → 读 temp 里的
  stdout/stderr → 组装同一个 `Dictionary`（字段一个没动，`launch` 也保留）。

踩到的坑：`Thread::start()` 返回的是 `Thread::ID`（uint64），不是 `Error`。
第一版写成 `if (worker.start(...) != OK)`，而 ID 从 1 开始，于是每次都被判成“线程起不来”，
`exec.run` 立刻返回 `exec_failed`、`duration_ms=26` —— 探针上表现为
`exec.run returned in 151ms`，很容易误读成“命令没被阻塞”。改成直接调用即可。

## 探针口径

`tests/g330_exec_bridge.py` 的 `timeout_sec` 从 15 提到 60：这台机器上第一次 spawn
偶发 ~10 s，6 秒命令 + 10 秒 spawn 正好越过 15 秒，被工具自己的 deadline 判成
`timeout`，红的原因与被测行为无关。客户端 90 秒 socket 超时仍然负责识别
“工具彻底无视 deadline”。

## 证据

同一份代码连跑 4 次：样本全答，失败样本 0。

| 轮次 | `exec.run` 阻塞 | 成功样本 | 最大延迟 |
| --- | --- | --- | --- |
| 1 | 16286 ms | 89 | 1064 ms |
| 2 | 8392 ms | 49 | 24 ms |
| 3 | 7855 ms | 46 | 24 ms |
| 4 | 8050 ms | 47 | 23 ms |

第一轮那次 16 秒（spawn 吃了 10 秒）恰恰是过去必红的形态，现在桥照答：89 条样本、
最大延迟 1 秒（当时的 15 秒 deadline 让它最终判 timeout，所以探针口径也一起调了）。
去掉打点、补 `<atomic>` 后 `g330` 连跑两次均
`EXEC_MS≈7.9s / OK_SAMPLES=46 / FAILED_SAMPLES=0 / PASS`。

## 回归（`-j 1`，一次一个引擎）

| 探针 | 结果 |
| --- | --- |
| `g330_exec_bridge` | PASS 12.4s |
| `g406_exec_run` | PASS 12.2s |
| `g285_sandbox` | PASS 4.3s |
| `g332_shell_read_loop` | PASS 5.3s |
| `g329_wait_budget` | PASS 7.8s |

`RUN_SUMMARY=5/5 failed=0 skipped=0`。

## 边界

- 仍然是同步语义：调用方拿到的还是最终结果，没有 job_id。`exec.run` 期间主线程依旧不出帧，
  所以 10 分钟的 `timeout_sec` 依然是 10 分钟没有画面 —— 真正的异步
  （立刻回 job_id、结果在下一次帧注入）仍是下一步。
- `sandbox_spawn` 本身没有内部超时，只有外面这层 120 秒宽容期；被放弃的那次会留下
  一个仍在跑的线程和它的暂存目录，日志里有 `ERR_PRINT` 可查。
- `playtest.run` 等其它在主线程等子进程的运行时工具没接这个泵（与 docs/316 的边界一致）。