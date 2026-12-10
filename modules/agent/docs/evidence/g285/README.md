# G285 工具宽容度与干净 PvZ 复跑

日期：2026-12-10

目标：用户要求“给他做工具呀，让 agent 会用”。这一轮不再只加系统提示，而是让工具接受模型自然会写的字段名，再用真实模型跑一遍干净 PvZ，确认它能不能少撞 schema、自己完成并停下来总结。

> 后续 G286 已把 `.tscn` 的 `workspace.read` 收紧为“只允许一次文本读”，第二次按 offset 读会被拦截并提示改用 `scene.query` / `workspace.search`；证据见 `docs/evidence/g286/README.md`。

## 结论先说

- 项目 Agent 在干净会话里 **12 次记录到的工具调用**完成关卡接入，探针统计 13 次（差 1 次未落聊天存档）。
- 状态从 G284 的 `max_steps` 变成 **`done:stop`**，最后给出完整简体中文总结。
- 外部 `pvz_verify` 真机 **36 PASS / 0 FAIL**：关卡加载、第四张卡、卡片资源、双发子弹、真实种植与开火全部通过。
- 工具调用从 G284 的 48 次降到 13 次（探针统计），其中 `workspace_read` 从 19 次降到 5 次，写类工具调用从 0 次变成 4 次（3 次 `scene_mutate` + 1 次 `scene_save`；成功写入 3 次，第一次 mutate 因重叠参数被拒）。
- `tools/check.py` 通过；G201、G273（headless + headful）、G72（headful）、G281（22/22）全部通过。

## 这次改了哪些工具

| 工具 | 改动 | 目的 |
|---|---|---|
| `scene.mutate` | `operation` / `action` 作为 `op`；`parent_path` 作为 `parent`；`scene` / `source_scene` 作为 `scene_path`；`node_name` 作为 `name`；`node_path` 作为 `node`；`props` / `values` 作为 `properties`；`property` + `value` 单属性写法 | 模型不用先背 canonical schema |
| `scene.mutate` | 动词别名：`instance` / `instantiate` / `add` / `add_child` → `create`；`set_property` / `update` → `set`；`remove` → `delete`；`move` → `reparent`；`connect_signal` → `connect` | 模型写“实例化”也能成功 |
| `scene.mutate` | 顶层 `scene` 作为 `scene_path`；`invalid_op` 返回 `aliases` 列表；重叠操作错误明确提示“拆成两次调用” | 失败时给下一步，而不是只报错 |
| `array_string` 参数 | 单个字符串自动包成数组 | `workspace.search` 的 `include:"main.tscn"` 不再报 `expected array<string>` |
| `workspace.search` | 新增 `path` 作为 `include` 别名；`path` / `include` / `exclude` 自动剥掉 `res://` 前缀 | 模型写文件路径就能搜 |

同步更新了 `specs/tools/scene.toml` 与 `specs/tools/workspace.toml` 的参数说明，`scene.mutate` 的 `operations` 描述里直接给了 create / set 示例和别名列表。

## 真实模型干净重跑

模型：`trae-cn/deepseek-v4.1-flash-max`，网关 `http://127.0.0.1:3425/v1/chat/completions`。

工具分布（`chat_5`，12 次记录）：

| 工具 | 次数 |
|---|---:|
| `workspace_read` | 5 |
| `scene_mutate` | 3（1 次重叠错误后拆成 2 次成功） |
| `scene_query` | 2 |
| `scene_save` | 1 |
| `workspace_search` | 1 |

关键变化：

- 同一份 `level_1.tscn` 已成功读取 2 次后，模型又同时发起的两次读取都被守卫拦截，返回 `precondition_failed`，要求停止读取、改用写工具。
- 模型随后改用 `scene_query` 看结构，再调用 `scene.mutate`；第一次把“创建子节点”和“设置父节点属性”放进同一批，因为子树重叠被拒；它自己拆成“先创建、再设置”两次，均成功。
- `scene_save` 走审批，批准后写盘；`scene_query` + `workspace_search` 回读确认两处都在。
- 最终 `status=done:stop`，`assistant_text` 为中文总结，明确写出 `Repeater` 实例、`card_list` 四项和“通过 scene.mutate / scene_save 完成”。

## 验证矩阵

| 项目 | 结果 |
|---|---|
| 构建 | `BUILD_EXIT=0` |
| `tools/check.py` | `checks: OK`（123 tools / 12 capabilities / 199 Python files） |
| G281 工具契约 | `PASS 22 / FAIL 0`，新增 `search_path_alias_ok`、`search_scalar_include_ok`、`scene_alias_create_ok`、`scene_alias_node_exists`、`overlap_error_explains_split` |
| G201 工具组 | `G201_RESULT=PASS` |
| G273 执行舞台 headless | `G273_RESULT=PASS` |
| G273 执行舞台 headful | `G273_RESULT=PASS`，截图完整右栏与三列舞台 |
| G72 审批 headful | `G72_RESULT=PASS` |
| PvZ 干净重跑 | `PVZ_CLEAN_STATE status=done:stop`、`PVZ_CLEAN_LEVEL_HAS_REPEATER=true`、`PVZ_CLEAN_LEVEL_CARD_LIST=true`、`PVZ_RESULT=PASS` |
| PvZ 外部真机验证 | `PASS=36 FAIL=0` |

## 可视化

右栏执行舞台在 560 px 栏宽下完整显示：三列“执行 / 画面 / 轨道”、彩色预览、`运行 4 个工具`、`全部完成`、`4/4 步 · 写入 2 次`，每行有工具名、路径和参数提示；没有出现右栏被裁。

窄栏仍只有约 250 px 给三列，长路径会换行；这是下一轮可继续压缩的点。

## 证据文件

| 文件 | 内容 |
|---|---|
| `clean-dialogue.md` | `chat_5` 的 25 条消息、12 次工具调用可读摘要 |
| `agent-chats-g285.json` | 完整聊天存档（43 KB） |
| `pvz-clean-g285.log` | 干净重跑探针日志，含 `PVZ_CLEAN_STATE` 与最终中文总结 |
| `pvz-verify-g285.log` | 外部真机验证日志，36 PASS / 0 FAIL |
| `g285-execution-stage.png` | 执行舞台完整右栏 |
| `g285-approval-card.png` | 待批准卡片与“允许一次 / 总是允许 / 拒绝” |
| `g285-execution-theater.png` | 执行剧场三列 |
| `g285-execution-theater-2d.png` | 2D 执行剧场 |
| `g285-execution-stage-inline.png` | Dock 内联舞台 |
| `g285-agent-stage.png` | Agent 舞台 |
| `pvz-repeater-cards.png` / `pvz-repeater-planted.png` / `pvz-repeater-fire.png` | 第四张卡、种植、双发子弹真机截图 |

## 复现

```powershell
# 1. 重置干净 worktree 的关卡到基线
git -C E:\GitHub\我的项目\pvz-agent-clean-test restore --source=d9aa333 --staged --worktree -- Scenes/levels/level_1.tscn

# 2. 起真实模型跑干净测试（GUI 进程，日志在 %TEMP%\pvz-clean-run.log）
powershell -ExecutionPolicy Bypass -File C:\Users\MSUser\AppData\Local\Temp\run_pvz_clean.ps1

# 3. 外部真机验证（必须危险档，才有 runtime.run）
& D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.exe `
  --path E:\GitHub\我的项目\pvz-agent-clean-test --editor --agent-allow-danger `
  --log-file $env:TEMP\pvz-verify-g285.log
```

## 还没解决的问题

1. **模型仍先读 5 次**：读取守卫能拦住第 3 次同目标读取，但模型会换目标或缩短 offset 继续读。下一步可以把“同一场景连续 `workspace.read`”也纳入守卫，或让 `scene_query` 默认不返回全量属性，减少“读不完”的诱因。
2. **`scene.mutate` 的重叠操作仍要两次调用**：错误信息已经明确提示拆分，模型这次一次就学会了；是否要在工具内自动拆分，仍需要先确认语义（创建 + 设置父属性是否应算一个事务）。
3. **`scene.save` 序列化 churn**：仍会移除 `load_steps`、补 `uid`/`unique_id`、把 `card_list` 写成字符串数组；Godot 能加载，36 项验证通过，但 diff 噪音大。
4. **G72 headless** 的鼠标点击仍不进审批按钮；headful 通过，属于测试夹具输入路径问题，不影响真实窗口。
