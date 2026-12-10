# G154 证据

| 文件 | 内容 |
|---|---|
| `build.txt` | 引擎增量构建，`Time elapsed: 00:00:12.17`，scons 退出 0 |
| `check.txt` | `tools/check.py`：121 tools / 12 capabilities / 154 Python 文件 OK |
| `g154-pack.txt` | 纯 `godot-team` 预设：8 角色、83 条 PASS、0 FAIL |
| `g154-merge.txt` | 预设 + 自定义 `docs` + 同名 `scene` 覆盖：9 角色、88 条 PASS、0 FAIL |
| `g148.txt` | G148 团队策略回归 PASS |
| `g149.txt` | G149 多角色并集回归 PASS |
| `g150.txt` | G150 父/子代理回归：17 请求、57 PASS、0 FAIL |
| `g6.txt` | Workbench 回归 PASS |
| `g5.txt` | 引擎内 LLM 回归 PASS |
| `g7.txt` | 外部桥/路由/预算回归 PASS |
| `g72.txt` | 写路径批准回归 PASS |

构建命令：

```powershell
cd D:\godot-master\godot-master
$env:PYTHONPATH="$env:TEMP\scons_pkg"
& D:\Dev\Python315\python.exe -c "import sys; from SCons.Script import main; sys.exit(main())" `
  platform=windows target=editor accesskit=no d3d12=no module_agenthost_enabled=no -j6
```
