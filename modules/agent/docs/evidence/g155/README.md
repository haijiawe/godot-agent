# G155 证据

| 文件 | 内容 |
|---|---|
| `build.txt` | 修复日志竞态并增加作业表反初始化释放后的增量构建，`EXIT=0`，`Time elapsed: 00:00:22.95` |
| `check.txt` | `tools/check.py`：122 tools / 12 capabilities / 155 Python 文件 OK |
| `exit.txt` | `--quit-after 2` 正常退出，`QUIT_EXIT=0` |
| `run.txt` | G155 驱动退出码 0、45 项 REQUIRED 全在 |
| `g155.log` | 真机 headless 探针：129 条 `G155_PASS`、0 条 `G155_FAIL`、`G155_RESULT=PASS` |
| `g6.txt` | Workbench 回归 `G6_RESULT=PASS` |
| `g154.txt` | G154 角色包回归：pack 83 项、merge 88 项 |
| `g148.txt` | G148 团队策略回归 PASS |
| `g149.txt` | G149 多角色并集回归 PASS |
| `g150.txt` | G150 父/子代理回归：17 请求、父 122 工具、子只读 36 工具、PASS |

G155 末尾的 `test_log_marker` 在本轮第一次运行时暴露出真实竞态：子进程已写 `exit.txt`，但重定向的 `build.log` 仍被 Windows 短暂锁住；旧实现遇到 `FileAccess::open` 返回空就直接放弃重试。修复后最多重试 10 次、每次 20 ms，并且打开失败也继续重试；`g155.log` 是修复后的完整通过记录。静态作业表也在 `uninitialize_agent_module` 里先 `memdelete`，避免静态 String 晚于引擎析构；`exit.txt` 记录正常退出码 0。

构建命令：

```powershell
cd D:\godot-master\godot-master
$env:PYTHONPATH="$env:TEMP\scons_pkg"
& D:\Dev\Python315\python.exe -c "import sys; from SCons.Script import main; sys.exit(main())" `
  platform=windows target=editor accesskit=no d3d12=no module_agenthost_enabled=no -j6
```
