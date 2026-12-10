# 254 · 剩余 5 组同效入口合并

> 状态：已实现并真机验收。工具面 **126 → 121**（T1 40→38 / T2 57→54 / T3 29）；团队包 **59 → 57**（51 shared / 6 exclusive）；23 岗位全部可达 121 个工具，每个工具仍只声明一次。

G253 合并 `logs.file` 后，审计清单还剩 5 组“同一能力、两个入口”。本轮不再新增工具，只把旧入口并进已有工具，用参数区分行为。

## 1. 合并表

| 旧入口 | 新入口 | 行为 |
|---|---|---|
| `resource.import` | `resource.import_settings action=import` | 保留 `path/paths/all/limit/async`；`get/set` 不变；导入仍走异步任务、8 路径确认门和 `resource.import_status` |
| `scene.batch` | `scene.mutate scenes[]` | `scene.mutate` 增加 `kind=tilemap\|gridmap\|node`、`scenes`、`node`、`save`、`atomic`；请求带 `scenes[]` 时转跨场景批量，单场景请求仍走原 typed 分支 |
| `project.create` | `project.setting action=create` | `project.setting` 增加 `action=set\|erase\|create` 与 `path/name/renderer/main_scene`；`create` 复用原三份文本暂存逻辑 |
| `runtime.profile` | `runtime.stats frames>0` | `runtime.stats` 增加 `frames` 0..240；`0` 返回即时快照，`>0` 返回逐帧聚合；返回字段沿用原 profile |
| `audio.layout` | `audio.query action=save\|load` | `audio.query` 增加 `action=query\|save\|load`、`path/overwrite/set_default`；布局动作仍走动态确认门、沙箱和 `.tres/.res` 限制 |

## 2. 岗位影响

合并后各岗位工具数：

| 岗位 | 变化 | 结果 |
|---|---|---|
| `art` / `localization` / `model-3d` | `resource.import` -1 | 45 / 24 / 36 |
| `environment` | `resource.import` + `scene.batch` -2 | 52 |
| `level` | `scene.batch` -1、`audio.layout` -1、`audio.query` +1 | 42 |
| `program-lead` / `engine-dev` | `project.create` -1 | 43 / 44 |
| `godot` | `project.create` + `runtime.profile` -2 | 63 |
| `server` | `project.create` + `runtime.profile` -2 | 51 |
| `audio` | `resource.import` + `audio.layout` -2 | 34 |
| `combat` / `numeric` / `performance` / `qa` / `tech-art` | `runtime.profile` -1 | 59 / 39 / 40 / 39 / 41 |

`audio.layout` 没有并进 `audio.mutate`：`level` 没有 `audio.mutate`，直接合并会让关卡岗获得整套音频写能力，属于扩权。实际做法是把布局读写并入 `audio.query`，同时把 `audio.query` 从 `runtime.read/T1` 调整为 `resource.write/T2`，并为 `level` 增加一个只读音频包。代价是只读档不再暴露 `audio.query`，但 `level` 仍然只拿到读总线与布局，不拿到 `audio.mutate`。

## 3. 语义边界

- `scene.mutate scenes[]` 的跨场景批量分支**不创建 UndoRedo action**，与旧 `scene.batch` 一致；`atomic=true` 仍做失败字节回滚。单场景 `scene.mutate` 仍走原撤销事务。
- `project.setting action=create` 的 capability 是 `editor.control` 且 `editor_only=true`；原 `project.create` 是 `workspace.write` 且非 editor-only。当前四个使用岗位都在编辑器进程内，且都已有 `project.setting`，所以合并后能力可达；独立的非编辑器建工程入口不再提供。
- `audio.query` 的布局分支使用动态确认门：`dry_run` 不写文件、不替换总线；真实 save/load 未确认返回 `confirmation_required`，确认后才执行。
- `runtime.stats frames>0` 仍只读游戏端点；`frames` 上限 240，超限由参数校验拒绝。

## 4. 验证

构建：`D:\godot-master\godot-master` 下 `module_agent_enabled=yes`，`BUILD_EXIT=0`。

| 检查 | 结果 |
|---|---|
| `tools/check.py` | 121 tools / 12 capabilities；23 roles、121 reachable、57 bundles；snapshot OK |
| `g62_import_all.py` | 23 / 0 |
| `g96_scene_batch_nodes.py` | 24 / 0 |
| `g16_audio.py` | 106 / 0 |
| `g24_audio_effects.py` | 79 / 0 |
| `g64_fourteen_capabilities.py` | 53 / 0 |
| `g76_tools.py` | 167 / 0 |
| `g150_subagents.py` | 父 121 / 子只读 34，PASS |
| `g161_game_team.py` | 250 项 PASS |
| `g167_team_writes.py` | 190 项 PASS |
| `g168_tool_gaps.py` | 63 项 PASS |
| `g40_import_settings.py` | 24 / 0 |
| `g126_plan_repair.py` | repair / budget / batch / scene 全 PASS |

证据：`docs/evidence/g254/tool-consolidation.txt`。

## 5. 未覆盖

- 跨场景 `scenes[]` 批量仍无 Undo，只能靠 `atomic=true` 回滚失败保存；成功后的跨场景修改是已提交事务。
- `audio.query` 改为写能力后，只读会话不再能看到音频查询；如果以后需要“只读也能看总线”，应拆出独立的只读音频工具，而不是把写入口降级。
- `project.setting action=create` 只覆盖编辑器进程；游戏进程不提供建工程。
