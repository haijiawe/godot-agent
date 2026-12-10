# G164 证据

三阶段跨重启验收：模式恢复、团队历史恢复、运行中任务重启后标为中断。

| 文件 | 内容 |
|---|---|
| `build.txt` / `build-exit.txt` | 最终增量构建；`BUILD_EXIT=0`，`00:01:48.90` |
| `run.txt` | headless 三阶段，14/20/17，共 51 项，`EXIT=0` |
| `run-headful.txt` | 真窗口三阶段，同样 51 项，`EXIT=0` |
| `phase1.log` | 第 1 次启动：切引擎模式、跑完 `engine-core` 成员、历史 `done` |
| `phase2.log` | 第 2 次启动：模式/历史/上次结果恢复，再派 `renderer` 后退出 |
| `phase3.log` | 第 3 次启动：历史 2 条，`renderer` 变 `interrupted`，UI/ambient 可见 |
| `workbench-team-history.png` | 真窗口团队页：历史 1 项、上次“引擎核心 · 完成 · g164_child_done” |
| `workbench-team-interrupted.png` | 真窗口团队页：历史 2 项、上次“渲染 · 已中断”、渲染卡片橙色“已中断” |
| `g163-run.txt` | 回归 G163 61 项 / 1 次 mock，`EXIT=0` |
| `g161-run.txt` | 回归 G161 106 项 / 7 次 mock，`EXIT=0` |
| `g162-run.txt` | 回归 G162 全权模式，`EXIT=0` |
| `g159-run.txt` | 回归 G159 91 项 / 16 次 mock，`EXIT=0` |
| `g157-run.txt` | 回归 G157 53 项 / 2 次 mock，`EXIT=0` |
| `check.txt` | 123 tools / 12 capabilities / 161 Python 文件，OK |
| `gen-check.txt` | `tools/gen-tool-specs.py --check` OK |

复跑：

```powershell
D:\Dev\Python315\python.exe tests\g164_persistent_team.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe
```

真窗口截图：

```powershell
D:\Dev\Python315\python.exe tests\g164_persistent_team.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe `
  --headful --evidence-dir docs\evidence\g164 `
  --shot-team docs\evidence\g164\workbench-team-history.png `
  --shot-interrupted docs\evidence\g164\workbench-team-interrupted.png
```
