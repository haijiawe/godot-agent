# 319 — 用 shell 读文件的惯性不再吃掉整轮预算

## 现象

g296 第 4 轮（`docs/evidence/g296/` 之外的临时现场，`g296-run4.log`）：主代理在 64 步里发了 23 次工具调用，其中 **17 次是 `exec.run`**，命令样本：

```text
powershell -NoProfile -Command "Get-Content project.godot -Raw"
powershell -NoProfile -Command "project.godot | findstr /n \"^\""
```

它既不派团队，也不写文件：把整个预算花在"用 PowerShell 读工程里有几个文件"上，最后一句话收尾，`CONTRACT_EXISTS=False`、`PIXEL_STATS={}`、验收根本没有对象可判。

这不是模型不会用工具，而是 `exec.run` 对读文件**太顺手**：一次调用能拿回任意多行，看起来比 `workspace.read` 灵活，代价却是一次步数 + 一次审批 + 一段 shell 启动时间，而 `workspace.read` 走的是进程内 IO 线程（`docs/88-g82-fast-read.md`，p50 0.85 ms）。

## 判据

`exec.run` 分不出"读"和"写"，所以守卫不去猜意图，只看命令长什么样（`llm/llm_agent.cpp` 文件级 static `_is_shell_read_command()`）：

- 命中任一写标记即判为**非读取**：`>`、`set-content`、`out-file`、`new-item`、`remove-item`、`move-item`、`copy-item`、`mkdir`、`rmdir`、`del `、`rm `、`mv `、`cp `、`echo `、`touch `、`git add|commit|checkout|reset`、`npm `、`scons`、`dotnet `。
- 否则命中任一读标记即判为**读取**：`get-content`、`type `、`cat `、`dir `、`ls `、`findstr`、`select-string`、`get-childitem`、`head `、`tail `、`wc `。

连续第 4 次仍在用 shell 读文件时，调用被拒：

```
precondition_failed
exec.run has only been reading files for the last 3 calls. Each one costs a step and an approval,
and returns what the in-process tools already have. Use workspace.read / workspace.list /
workspace.search instead.
```

被拒不算"读成功"，所以计数器不再上涨；任何一次非读取的 `exec.run` 成功、任何一次写工具成功、以及每个回合起点都会把它清零。`read_only_streak` 早就有同一套语义（重复读同一目标才计数），这里只是把它按"读的是什么"而不是"读的目标"再补一条。

## 一个自己挖的坑

第一版探针四次 `AGENT_SHELL_CHECK` 全是 `read=1 streak=0`：分类函数判对了，计数器却永远是 0。原因在分录顺序 —— `exec.run` 不是只读工具，它走 `_execute_tool()` 的 `else`（写侧）分支，而我在写侧成功分支里顺手插了一句 `shell_read_streak = 0;`（跟着 `read_only_streak = 0;` 一起写的），于是 `shell_read_streak++` 刚加一，下一行就被同一分支清掉。修法是让写侧清零带条件：

```cpp
if (!shell_read) {
    shell_read_streak = 0;
}
```

**教训**：给"写侧分支"加复位语句时，要先确认这个工具真的落在写侧之外 —— `exec.run` 是写能力工具，但可以是读行为。

## 证据

新探针 `tests/g332_shell_read_loop.py` + fixture `tests/fixtures/g332-shell-read-loop/`：mock 模型连续 4 次要求 `exec.run {"command":"type project.godot"}`，第 5 次要求 `workspace.read`，第 6 次再回 shell。16 条检查（一开始写过一条 `llm_set_roles(["orchestrator"])`，但该 fixture 没有团队策略，`llm_set_roles` 正确地返回 `unsupported`，与本探针无关，已删），关键断言：

| 检查 | 含义 |
|---|---|
| `shell_reads_ran` | 前三次 shell 读**真的执行了**（否则守卫变成了"一开始就不许用 shell"，那是另一种坏） |
| `fourth_blocked` | 第四次 `exec.run` 返回 `ok=false` / `code=precondition_failed` |
| `block_names_tool` | 拒绝文案里点名 `workspace.read`，不是空泛的"不要这样做" |
| `read_tool_ran` | 改用 `workspace.read` 成功 |
| `shell_allowed_after_reset` | 之后 shell 又能用（守卫不会把回合焊死） |
| `streak_after_reset` | `llm_state.shell_read_streak == 1`（复位后只涨了一次） |

A/B：守卫在位上但计数被写侧复位（也就是"第一版"）时 → `G332_CALL[3]=exec.run ok=true`、`fourth_blocked` / `block_names_tool` / `streak_after_reset` 三条红，`G332_SHELL_STREAK=0`；修好分录顺序后 `RUN_PASS=g332_shell_read_loop` 5.3s，`G332_MOCK_REQUESTS=7`、`G332_CHECKS=16`。

同批回归（单进程串行）：g159 / g164 / g167 / g269 / g270 / g329 / g330 / g332 / g5 / g6 全绿；`tools/check.py` 7 步 OK。

## 仍然没管的

- **并行批次不走 `_execute_tool()`**（同 `docs/315-parallel-batch-accounting.md` 的老账）：`max_parallel_tool_calls > 1` 时同一批里的 4 个 `exec.run` 绕开这条守卫。
- 判定是按命令文本匹配，`powershell -Command "& {Get-Content x}"` 这类变形会被当成非读取而放行 —— 宁可漏拦，不可误伤（误伤会让正常的 `exec.run` 构建、测试全部失败）。
- 这不是"修好 g296"：g296 还缺"零写入回合不许当完成"的硬门，见 `docs/317-child-step-budget.md` 末尾。