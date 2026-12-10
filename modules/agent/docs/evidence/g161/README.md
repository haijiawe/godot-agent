# G161 证据：专业游戏研发团队

所有日志来自本机 `D:\godot-master\godot-master` 的 v2-only Windows 编辑器构建（`module_agenthost_enabled=no`），运行目录是临时复制的 `tests/fixtures/g161-game-team` 工程。

## 结果

| 文件 | 内容 | 关键结果 |
|---|---|---|
| `build.txt` | 最终增量构建 | `BUILD_EXIT=0`，45.08 秒 |
| `check.txt` | `tools/check.py` | `123 tools / 12 capabilities / 158 Python 文件`，`checks: OK` |
| `gen-check.txt` | `tools/gen-tool-specs.py --check` | `tool-contracts: OK (123 tools, 12 capabilities)` |
| `run.txt` | G161 驱动 stdout | `G161_CHECKS=106`、`G161_MOCK_REQUESTS=7` |
| `g161-output.txt` | G161 探针完整输出 | `G161_FAILURES=0`、`G161_RESULT=PASS` |
| `shot.txt` | headful 截图运行 | 106 项、7 请求 |
| `g6.txt` | Workbench 回归 | `G6_RESULT=PASS` |
| `g148.txt` | 团队策略回归 | `G148_RESULT=PASS` |
| `g149.txt` | 多角色回归 | `G149_RESULT=PASS` |
| `g150.txt` | 只读子代理回归 | 父 123 / 子 36，`G150_RESULT=PASS` |
| `g154.txt` | 通用游戏制作角色包回归 | pack + merge PASS |
| `g155.txt` | 引擎团队与构建回归 | 45 项 |
| `g157.txt` | 引擎团队回归 | 53 项 |
| `g159.txt` | 受控写入回归 | 91 项 / 16 请求 |

## 断言重点

- `policy_role_count`：8 个角色（制作人 + 7 名专业成员）。
- `policy_chinese_labels` / `policy_role_descriptions`：中文标签与非空职责。
- `designer_has_workspace.batch`、`level_has_scene.mutate`、`narrative_has_localization.mutate`、`art_has_image.mutate`、`audio_has_audio.mutate`、`engineer_has_engine.build`、`qa_has_test.run`：各角色工具面隔离。
- `first_batch_reports` / `second_batch_reports` / `team_report_contains_all`：7 名成员真实完成并进入汇总报告。
- `workbench_roster_cards` / `workbench_designer_card`：团队页 4×2 八张卡，系统策划卡片可见。
- `workbench_role_ids_hidden` / `workbench_role_labels_chinese`：角色选择器只显示中文标签。

## 截图

`workbench-game-team.png`：制作人 + 系统策划、关卡策划、叙事策划、美术、音频、程序、测试，4×2 卡片全部完成。

`workbench-game-report.png`：团队汇总报告，成员 7 人、完成 7、失败 0、待批准写入 0。

## 复跑

```powershell
D:\Dev\Python315\python.exe tests\g161_game_team.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe --keep

D:\Dev\Python315\python.exe tests\g161_game_team.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe `
  --headful `
  --shot-team E:\GitHub\我的项目\godot-agent-v2-wt\docs\evidence\g161\workbench-game-team.png `
  --shot-report E:\GitHub\我的项目\godot-agent-v2-wt\docs\evidence\g161\workbench-game-report.png
```
