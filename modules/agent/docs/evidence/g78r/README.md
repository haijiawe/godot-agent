# G78R 证据索引

全部来自 2026-12-04 的真机执行（Windows，Godot 4.8.beta.custom_build）。

| 文件 | 结果 |
|---|---|
| `release-gate.json` | `RELEASE_GATE=PASS`，5 步全绿；安装包 `dist/godot-agent-v2-setup.zip` |
| `release-gate.txt` | gate 的完整控制台输出 |
| `acceptance.txt` | 20/20 任务 PASS、4/4 故障恢复 PASS、`G78R_FAILURES=0` |
| `perf.json` | `tools/list` p95 3.13 ms、`workspace.read` p95 8.43 ms、`agent/snapshot` p95 3.10 ms |
| `installer-check.txt` | 安装包 19/19 检查 PASS，含真实复制、安装后引擎启动、卸载 |

复现：

```powershell
D:\Dev\Python315\python.exe tools\release_gate.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe
```

单跑：

```powershell
D:\Dev\Python315\python.exe tests\g78r_release.py --exe <console.exe> --keep
D:\Dev\Python315\python.exe benchmarks\g78r_release_perf.py --exe <console.exe>
D:\Dev\Python315\python.exe tools\installer.py --check --exe <console.exe>
```
