# G163 证据

工作模式：游戏开发 / 引擎开发 / 项目策略。

| 文件 | 内容 |
|---|---|
| `build.txt` | 增量构建输出（`module_agent_enabled=yes`、`agenthost=no`） |
| `build-exit.txt` | `BUILD_EXIT=0`，1 min 38 s |
| `run.txt` | G163 驱动 headless stdout：61 checks、1 次 mock 请求 |
| `run-headful.txt` | G163 驱动真窗口 stdout：61 checks、团队页截图已保存 |
| `g163-output.txt` | 探针完整输出：`G163_RESULT=PASS`、`G163_FAILURES=0` |
| `run-summary.txt` | 结果摘要与关键断言 |
| `check.txt` | `tools/check.py`：123 tools / 12 capabilities / 160 Python 文件 |
| `gen-check.txt` | `tools/gen-tool-specs.py --check` 通过 |
| `g161.txt` / `g161-run.txt` | G161 最终二进制回归：106 checks、7 请求 |
| `g162.txt` / `g162-run.txt` | G162 最终二进制回归：33/0、2 请求（驱动退出 0） |
| `g159.txt` / `g159-run.txt` | G159 最终二进制回归：91 checks、16 请求 |
| `g157.txt` / `g157-run.txt` | G157 最终二进制回归：53 checks、2 请求 |
| `workbench-engine-team.png` | 真窗口团队页：顶栏“在线 · 编辑器 · 引擎开发”、引擎研发团队 8 张卡片（编排者 + 7 名成员）、待命提示“等待编排者派工” |

复跑：

```powershell
D:\Dev\Python315\python.exe tests\g163_work_modes.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe
```
