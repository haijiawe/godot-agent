# 323 执行舞台退役后，两个探针还在测幽灵

## 现场

`g273_visual_execution` 一直红在 `G273_FAIL=visual_stage "<Object#null>"`：

```gdscript
var stage := base.find_child("ExecutionStage", true, false) as PanelContainer
_visual_check(stage != null and stage.visible, "visual_stage", stage)
```

`ExecutionStage` 在整个 C++ 侧已经不存在了。`git log -S'"ExecutionStage"'` 指向两笔提交：

- `79017aab` *retire the execution stage strip now that steps are visible in the editor*（停用条带）
- `51ccb5cc` *delete the retired execution stage and theater code*（删掉 2024 行实现）

也就是**产品侧是有意退役**：步骤与改前改后已经在编辑器里直接可见，dock 上方那条固定的执行舞台成了重复信息。但探针、驱动标记和文档 `docs/269`、`docs/270` 都还留在"舞台存在"的世界里。

为什么 `g126_plan_repair` 一直绿？因为它的 visual 分支只在 `--g126-mode=visual` 时才跑，而 CI 跑的是默认的 repair 模式。红只出现在 `g273`（以及同样驱动 visual 模式的 `g274_visual_persistence`）上 —— 这正是"探针没人跑就会漂"的典型。

## 处理

不是恢复 2024 行代码，而是把探针一起退役：

1. 删除 `tests/g273_visual_execution.py`、`tests/g274_visual_persistence.py`。
2. `tests/fixtures/g126-project/addons/g126_probe/plugin.gd` 删掉 `_run_visual` / `_run_visual_inline` / `_run_visual_2d` / `_run_visual_reload` 四个函数与它们的 dispatch 分支（1194–1997、2353–2382、2396–2399、2437–2440 行，共 842 行），并从 mode 白名单里去掉 `visual` / `visual_reload`。
3. `tests/g126_plan_repair.py` 删掉 `VISUAL_MARKERS` / `HEADFUL_VISUAL_MARKERS` 两张标记表和 `if mode == "visual"` 的校验分支。
4. mock 侧 `g273-visual` / `g273-inline` 的应答分支保留：它们只是普通 prompt 分支，没被请求就不会触发，留着以便舞台若回归可复用。

## 验收

| 检查 | 结果 |
|---|---|
| `python tools/check.py` | 7 步全 OK（py 280 → 278） |
| `g126_plan_repair` | PASS 12.0s（repair 模式，probe 删 842 行后仍绿） |

## 教训

删 UI 的那一笔只动了 `agent_dock.cpp/.h`，没跑探针也没改 `docs/269`、`docs/270`。**退役一个界面，必须同批退役断言它的探针**，否则下一个接手的人会花一整天去找一个已经不存在的节点。

`g273`/`g274` 仍是 `docs/307-probe-baseline.md` 红名单里的名字；那份文档是当轮快照，按历史保留不改。