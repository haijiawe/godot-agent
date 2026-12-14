# 317 写成员必须有足够步数，预算耗尽不许算完成

## 现场

真模型团队跑（`g296`）最反常的一段不是"没写文件"，而是**主代理认为已经写完了**：

```
team: sub-1 task="probe" max_steps=4
team: sub-2 … write=false write_paths=[]
team: sub-4 task="probe: use workspace.write to write hello to res://breakout/probe.txt …"
主代理 8 次 exec.run，命中 res://breakout/probe.txt 就收工
```

产物只有 6 字节的 `probe.txt`，四个 godot 成员全部 `cancelled`（steps 3/1/0/2）。
把 team 记录和代码对上以后是两个独立的坑，都不在"守卫拦写入"那一层。

## 坑一：写权限 + 4 步预算 = 必然失败

`llm_subagent_spawn` 允许 `max_steps` 低到 1，而写成员的真实开销是
"第一轮定位 + 每个文件一次调用 + 回读一次"。`Subagent` 结构体默认
`max_steps = 4`，主代理照抄默认值派任务，成员在写出任何东西之前就被步数掐死，
再看状态是 `cancelled`，读起来像工具坏了。

修法是给写权限配一个下限，而不是让调用方自己猜：

```cpp
constexpr int kMinWriteChildSteps = 16;
const bool steps_raised = p_write_enabled && p_max_steps < kMinWriteChildSteps;
```

回包里带 `max_steps` / `max_steps_raised` / `max_steps_note`，
把"你要求 5 步、我抬到 16 步、原因是什么"直接写在主代理读得到的地方。
只读成员不受影响：只读勘察一步两三个调用就够，抬了反而浪费。

## 坑二：`done` 把两种结局混成一个

更隐蔽的一条：子代理**跑完步数**和**做完任务**走的是同一个 `phase == "done"`，
`_poll_one_subagent` 看到 done 就把 `status = "done"`、把 `error` 清空。

于是"成员被步数掐断、只写了一段收尾话"在 `agent.team status` 和团队报告里
与"成员干完了"完全一样。`g296` 的 `sub-4` 就是这么被当成"probe 成功"的：
它确实回了一行字，只是那行字是预算耗尽的交代。

修法是把这个区别记下来，并且在三处都说出来：

- `Subagent::budget_exhausted`：`phase == done` 时看子代理自己的 status，
  `max_steps` / `done:summary` 两个值都算耗尽；
- `agent.wait` / `agent.subagents`：回包带 `budget_exhausted` 和一句
  "只能当收尾话，不能当完成"；
- 团队报告：成员行下面补一行 `Step budget: used all N steps …`，
  并在 `members[]` 里带同样的布尔值。

## 证据

`tests/g159_write_team.py` + `tests/fixtures/g159-write-team` 加了两段，检查数 102 → 115：

| 检查 | 断言 |
|---|---|
| `write_spawn_steps_floor` | 要 5 步 + 写权限，`started[0].max_steps == 16` |
| `write_spawn_steps_raised` | 回包 `max_steps_raised == true` |
| `floor_child_done` | 需要 6 次读 + 一次汇报的写成员，仍然 `done` |
| `floor_child_used_over_budget` | 该成员实际用了 **> 5** 步 |
| `floor_child_max_steps` | 快照里 `max_steps == 16` |
| `floor_child_report` | 收尾文本是它自己的报告，不是被掐断 |
| `budget_child_*`（4 条） | 只读成员 5 步跑光：`status=done` 但 `budget_exhausted=true` |
| `team_report_budget_member` | 团队报告 `members[]` 里同样带这个标记 |

A/B 两次都红在该红的地方：

- 把 `kMinWriteChildSteps` 改成 `1`（等于关掉抬升）重编译：
  `write_spawn_steps_floor` / `steps_raised` / `floor_child_used_over_budget` /
  `floor_child_max_steps` / `floor_child_report` 五条红，子代理 `steps=5 max_steps=5`
  且收尾文本是模型在无工具轮次里的兜底回复。
- 预算标记还没写进 `agent_host.cpp` 时：`budget_child_done` / `budget_child_steps` 绿，
  `budget_child_flagged` 红 —— 正是"掐断读成完成"这个 bug 本身。

绿：`G159_CHECKS=115`，17.1 s；同批回归 `g164` 15.3 s、`g167` 12.1 s、
`g269` 9.9 s、`g270` 13.3 s、`g329` 7.3 s、`g330` 11.0 s 全绿。

## 还没解决的

- 主代理仍然可以派 `task="probe"` 这种只有一句话的成员，并反复 `agent.cancel`。
  步数下限只保证"给它步数它能干完"，不保证"派的任务是对的"。
- `g296` 里 `sub-2`/`sub-3` 是完整任务却 `write=false`，系统侧文案称会
  "re-dispatching with write scope"，但这句话在源码里 Grep 不到，来源仍未确认。
- `playtest_state` 未注册、`acceptance.json` 不落盘，两条都与本文件无关。

## 复现

```powershell
cd modules\agent
python tests\run_all.py --filter 'g159' -j 1 --timeout 300 --exe '..\..\bin\godot.windows.editor.x86_64.console.exe'
```

`kMinWriteChildSteps` 的 A/B：把它改成 `1`，`build.ps1 -Jobs 8`，再跑一次同样命令。