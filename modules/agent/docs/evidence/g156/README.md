# G156 证据

| 文件 | 内容 |
|---|---|
| `workbench.png` | 真窗口 Workbench 截图：深色 `AGENT` 品牌头、在线/工具徽标、左侧会话与角色栏、`IDLE` 阶段徽标、空状态、卡片化 composer、`build · allow 16` 角色状态 |
| `run.txt` | 同一次 headful 启动的完整输出：`G156_SCREENSHOT=... ERROR=0`，随后 G155 探针 `G155_FAILURES=0` / `G155_RESULT=PASS` |

截图由 `tests/fixtures/g155-engine/addons/g155_probe/plugin.gd` 的 `--g156-shot=<absolute png>` 入口生成。先复制夹具到临时目录（避免污染仓库），再用真窗口启动：

```powershell
$tmp=Join-Path $env:TEMP ('g156-shot-'+[guid]::NewGuid().ToString('N').Substring(0,8))
$proj=Join-Path $tmp 'project'
Copy-Item tests\fixtures\g155-engine $proj -Recurse
$shot="$PWD\docs\evidence\g156\workbench.png"
& D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe `
  --editor --path $proj --agent-allow-danger "--g156-shot=$shot"
```

截图里 `Chat` 页已切换为 Agent 风格工作区，Tab 名/顺序仍是 G6 契约的 `Chat, Agents, Approvals, Resources, Tasks, Activity, Problems, Diff`；`ChatShell/ChatSidebar/ChatMain/ChatComposer/ChatEmpty/ChatPhase` 节点由 G155 探针同时断言。
