# G219：真实模型 e2e 的 `exit=4294967295` 定位与修复

## 结论

`exit=4294967295`（Windows `0xFFFFFFFF`，Python 读成 `-1`）不是 Godot 引擎崩溃，
也不是 `.console.exe` 包装器主动杀死了编辑器。它是 **Windows 上
`TerminateProcess(..., 0xFFFFFFFF)` 的退出码**，最常见的调用者是 PowerShell
`Stop-Process -Force` / .NET `Process.Kill()`。包装器只是忠实地用
`GetExitCodeProcess` 把这个退出码返回给测试，所以看起来像包装器“制造”了 `-1`。

这次修复做三件事：

1. 测试默认继续直接启动 `godot.windows.editor.x86_64.exe`，不经过包装器；
2. 默认给编辑器创建一个**唯一文件名的硬链接**再启动，避开环境里按
   `Get-Process godot* | Stop-Process -Force` 做的残留清理；
3. 只有超时才 `taskkill`，不再在每次正常退出后的 `finally` 里杀进程树；
   `-1` 明确标注为外部终止，并只对这种退出重试。

## 关键证据

### 1. `-1` 是外部终止码，不是引擎退出分支

- `taskkill /PID <pid> /F` 实测子进程退出码是 `1`。
- `Stop-Process -Id <pid> -Force` 实测子进程退出码是 `-1`。
- 引擎里所有 `set_exit_code()` 调用只有 `EXIT_FAILURE`（1）；`SceneTree::quit()`
  只在测试夹具里用 `0`/`2`；`engine_quit` 工具把 `exit_code` 限制在 `0..255`。
  没有 `-1` 的引擎退出路径。
- 注入 `kernel32!ExitProcess` 钩子后连续 10 次运行，钩子每次都记录
  `CALL ExitProcess code=0`，没有一次 `code=4294967295`。

### 2. 包装器没有提前关闭 Job

失败样本 `probe-30396.log`（子进程 `pid=6864`）的顺序是：

```text
14:35:35.823 iocp_wait code=6   # NEW_PROCESS
14:36:12.669 iocp_wait code=7   # EXIT_PROCESS
14:36:12.719 iocp_wait code=4   # ACTIVE_PROCESS_ZERO
14:36:12.720 child_exit_before_close=4294967295
14:36:12.720 job_closed
14:36:13.110 return exit=4294967295
```

子进程先退出，Job 的 active 计数才归零，包装器随后才关 Job 并返回同一个退出码。
日志里没有 `console_ctrl`，也没有 `unhandled_exception`。因此失败不是
“包装器在子进程还活着时关 Job”，而是子进程先被外部以 `-1` 终止。

Job 句柄继承检查也没有发现子进程持有 Job 句柄：
`job_handle_inherit_before=0`、`job_handle_inherit_after=0`。`CloseHandle(pi.hThread)`
的句柄值与 Job 句柄值不同，排除句柄碰撞。

### 3. 其余对照

| 启动方式 | 运行数 | `-1` | 说明 |
|---|---:|---:|---|
| 直接 `.exe` | 24 | 0 | 无包装器 |
| `.console.exe` | 20 | 1 | 包装器透传子进程的 `-1` |
| 探针 `full`，无备份/无钩子 | 5 | 1 | 失败样本 `probe-30396` |
| 探针 `full`，Job 句柄备份 | 5 | 0 | 样本小 |
| 探针 `full`，注入 ExitProcess 钩子 | 10 | 0 | 每次都是 `ExitProcess code=0` |
| 探针 `nokill` | 3 | 0 | 样本小 |

这些数字说明 Job 配置会放大问题，但**不是 `-1` 的来源**；真正的来源在测试进程之外。

## 修复

`tests/real_model_e2e.py`：

- `DEFAULT_EXE` 保持直接 `godot.windows.editor.x86_64.exe`。
- 新增 `_isolate_exe()`：在 Windows 上给直接编辑器创建
  `real_model_editor_<pid>_<random>.exe` 硬链接，用这个别名启动。硬链接不复制
  165 MB 镜像，只增加一个目录项；按 `godot*` 名字做清理的脚本不会命中它。
  控制台包装器不隔离，因为包装器靠自己的文件名推导真实子进程路径。
- 新增 `--no-isolate-exe` 关闭隔离；`_remove_alias()` 带重试清理别名，
  避免编辑器镜像释放延迟留下目录项。
- `_run_editor()` 的 `finally` 仍调用 `_kill_tree()`，但 `_kill_tree()` 先用
  `proc.poll()` 判断：正常 `communicate()` 返回后进程已退出，不会再执行
  `taskkill`；只有超时或 `communicate()` 异常留下活进程时才杀进程树。这样既保留
  异常清理，也不会因为 PID 重用误杀下一轮的子进程。
- `_is_killed_exit()` 仍识别 `-1`/`0xFFFFFFFF`，但错误行明确写
  `external Stop-Process/.NET Process.Kill`；`--retry-killed` 只重试这种外部
  终止，真实 `FAIL`/缺 `PASS` 标记仍然直接红。

夹具保持 `run/flush_stdout_on_print=true` 与按 PID 的 `--diag` 日志。

## 验证

```text
D:\Dev\Python315\python.exe tests\real_model_e2e.py \
  --endpoint http://127.0.0.1:3425/v1 --model auto/deepseek-v4.1-flash \
  --runs 1 --retry-killed 0
  REAL_RUNS=1 PASSED=1

# 同一命令再跑 1 次（默认 --retry-killed 1）
  REAL_RUNS=1 PASSED=1

# 硬链接别名清理后没有 real_model_editor_*.exe 残留
```

## 未决

- **谁调用了 `Stop-Process`/`Process.Kill()` 仍未定位到具体进程。** Windows
  事件日志没有 4688/4689 进程审计，也没有 WER 记录；本仓库、测试驱动和夹具都
  没有对 `godot*` 调 `Stop-Process`。环境里文档和历史操作出现过
  `Get-Process godot.windows.editor* | Stop-Process -Force`，这是目前最吻合的
  外部来源，但不能仅凭日志断言是哪一次脚本/工具执行的。
- 唯一文件名隔离只能挡住**按名字**的清理；如果外部按 PID 直接
  `TerminateProcess(..., -1)`，仍然会得到 `-1`。此时测试会把它标成外部终止并
  按 `--retry-killed` 重试，而不会误报成引擎崩溃。
- `--retry-killed` 默认 1 仍可能掩盖一次真实的 `-1` 外部终止；长循环建议显式
  `--retry-killed 0` 观察原始失败率。
- D: 盘当前 0 字节可用，e2e 的 stdout 重定向要写到 E:；测试工程本身仍在 C: 的
  临时目录，不受影响。
