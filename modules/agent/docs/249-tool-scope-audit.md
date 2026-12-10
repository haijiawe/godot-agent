# 249 工具重复与岗位范围审计（2026-12-08）

> 对象：`specs/tools/*.toml` 的 128 个工具（T1 42 / T2 57 / T3 29）、`team_policy.cpp` 的 23 个游戏岗位。G252 已把 `agent.list` 并入 `agent.team status`，G253 已把 `logs.file` 并入 `logs.query source=file`，G254–G258 已把 `resource.import`、`scene.batch`、`project.create`、`runtime.profile`、`audio.layout` 分别并入 `resource.import_settings`、`scene.mutate`、`project.setting`、`runtime.stats`、`audio.query`；当前为 **121 工具 / T1 38 / T2 54 / T3 29**。
> 结论：**0 个同名工具、0 个不可达工具；6 组“同一件事两个入口”；裁掉 42 个岗位授权槽；新增一个常驻闸门防止回潮。**

## 0. 先分清三种“重复”

| 类型 | 定义 | 数量 | 是否浪费额度 |
|---|---|---:|---|
| 同名重复 | 两个 spec 声明同一个工具名 | 0 | 是（会直接冲突） |
| 授权重复 | 同一岗位的 allow 里，具体工具已被本岗位的通配符覆盖 | 1（已修） | 否（`list_tools_for_roles` 对唯一工具表过滤，不会生成两份 schema） |
| 能力重叠 | 两个不同工具能完成同一动作 | 6 组同效 + 9 组语义重叠 | 是（模型会多带一份 schema，还可能选错入口） |

所以“省额度”不能靠删 allow 里的重复字符串，真正有效的是**把岗位不该有的能力域拿掉**，以及**合并同效工具**。

## 1. 六组同效入口

| # | 两个入口 | 重合到什么程度 | 现在的用法 | 建议 |
|---|---|---|---|---|
| 1 | `agent.team` 的 `spawn/status/cancel` vs `agent.spawn`、`agent.cancel`、`agent.list` | 都操作同一张子代理表；team 多了队列、审批、汇总 | 团队派工走 `agent.team`；临时单子代理走 `agent.spawn` | **已并入（G252）**：`agent.list` 删除，改用 `agent.team action=status`；`summary.read_only` 保留原字段 |
| 2 | `editor.open`（`.tscn`）vs `scene.open` | 都能把场景装进编辑器 | 场景走 `scene.open`，脚本跳行走 `editor.open` | 候选：`editor.open` 只接脚本 |
| 3 | `engine.settings`（`scope=project` + `set`）vs `project.setting`、`project.input`、`project.autoload`、`project.plugin` | 都写 `ProjectSettings`；typed 工具多了白名单和类型收敛 | 岗位一律用 typed；`engine.settings` 只留给 `engine-dev`/`program-lead` | 候选：写 project 时拒绝并指向 typed |
| 4 | `scene.batch`（node/cell）vs `scene.mutate` + `tilemap.mutate` + `gridmap.mutate` | 单场景内的 add/remove/rename/move、cell 写入完全重合 | 单场景用 typed；跨场景原子批处理才用 `scene.batch` | 保留：它是唯一的“多场景原子”入口 |
| 5 | `resource.import_settings`（`reimport=true`）vs `resource.import` | 都能触发同一文件的重新导入 | 改导入选项用 `import_settings`；全工程扫描用 `import all=true` | 候选：`import` 增加 options 后合并 |
| 6 | `runtime.run`（`capture=true`）vs `runtime.capture` | 都能拿一帧游戏画面 | 启动即截用 `run`；要 `save_to`/像素采样用 `capture` | 候选：`run` 去掉 `capture` 参数 |

## 2. 九组语义重叠，但保留

| 组 | 为什么不合并 |
|---|---|
| `test.run` vs `script.run` | 前者跑断言入口并汇总 passed/failed，后者是临时调一个方法 |
| `resource.save`（`.tscn`）vs `scene.save` | 前者存“已加载资源句柄”，后者存“编辑器里正在编辑的场景” |
| `project.query` vs `project.autoload/plugin/export.preset` 的 list | 前者给摘要，后者给逐项细节并负责写 |
| `editor.selection` vs `editor.view` | 前者是小的选择读写，后者是相机/工具/框选/gizmo 的大入口 |
| `workspace.batch` vs `resource.relocate/delete` | 前者是通用文件操作，后者带引用检查和回滚 |
| `world/particles/material/theme/shader/audio.query` vs `scene/resource.query` | 领域读取做了类型化整形（环境、粒子、uniform、样式盒、总线） |
| `physics/world/particles/skeleton/material/theme.mutate` vs `scene.mutate` | 领域写入有校验、批量语义和单次 Undo；`scene.mutate` 是通用兜底 |
| `engine.call` vs `engine.object` | 前者一次性实例化并自动释放，后者是跨调用保活的句柄 |
| `playtest.run` vs `runtime.run + input + capture + wait` | 前者是一份可复现的脚本化场景，后者是手动原语 |

## 3. 已裁的岗位授权（42 槽）

口径：每个岗位实际下发的工具 schema 数；`agent.team` 的 roster 仍返回完整 allow。

| 岗位 | 前 | 后 | 去掉 | 理由 |
|---|---:|---:|---|---|
| `art` 主美术 | 51 | 46 | `animation.mutate/tree/tree_graph/tree_query`、`task.cleanup` | 主美术审动画，不写动画；保留 `animation.query/playback` 做审片 |
| `concept` 原画 | 30 | 25 | `resource.delete/relocate/import/import_settings`、`task.cleanup` | 原画出图，不负责资产搬迁/删除/导入 |
| `numeric` 数值 | 45 | 40 | 同上四项、`task.cleanup` | 数值只读写数据资源，不删资产、不导源文件 |
| `localization` 本地化 | 28 | 25 | `resource.delete/relocate`、`task.cleanup` | 翻译仍需 `resource.import/import_settings` 导入 CSV/PO |
| `release` 发布 | 31 | 28 | `project.autoload`、`project.create`、`task.cleanup` | 发布消费工程，不创建工程、不改 autoload |
| `godot` Godot 开发 | 68 | 66 | `engine.settings`、`task.cleanup` | `project.*` 已覆盖工程设置；EditorSettings 不是游戏开发职责 |
| `server` 服务端 | 56 | 54 | `engine.settings`、`task.cleanup` | 同上 |
| `ui` UI/UX | 45 | 43 | `scene.batch`、`task.cleanup` | UI 改单场景；跨场景批处理归关卡/地编 |
| `combat` 战斗 | 62 | 60 | `scene.batch`、`task.cleanup` | 战斗改单场景；跨场景批处理归关卡/地编 |
| 其余 13 岗 | — | −1 | `task.cleanup` | 任务历史清理是父代理家务，子代理只保留 `task.plan/status/verify` |

合计：20 个领域槽 + 22 个 `task.cleanup` = **42 槽**。裁完 22 个成员岗位为 **25–66 个 schema**（原 28–68），`orchestrator` 28 不变。

## 4. 必带基线（9 个）

裁完后 23 个岗位都带的只有 9 个：

| 工具 | 作用 |
|---|---|
| `workspace.read` / `workspace.search` | 读文件、搜文本 |
| `workspace.symbols` / `workspace.diagnostics` | 读 GDScript 声明、拿静态诊断 |
| `project.query` | 看工程元数据、autoload、插件、导出预设摘要 |
| `editor.view` | 看编辑器视口/截图/相机 |
| `task.plan` / `task.status` / `task.verify` | 立计划、看状态、记验收 |

接近必带（20–22/23）：`resource.query`、`git.status/diff/log`、`editor.open`、`scene.query`。这 9 个是“任何岗位都要有的眼睛”；其余按岗位给。写岗位的最低配是 `workspace.apply_patch`（或 `batch`）+ `scene.mutate` + `scene.save` + `resource.mutate` + `resource.save` + `test.run`/`playtest.run`。

## 5. 可退役/合并候选（未执行）

按“合并后不丢能力”的口径，工具面可从 128 降到约 121：

| 合并 | 省 | 做法 |
|---|---:|---|
| `agent.list` → `agent.team status` | 1 | team status 已返回成员、状态、预算；补 `write_enabled` 即可（G252 已完成） |
| `resource.import` → `resource.import_settings` | 1 | `all=true` 与 `path` 合并进一个入口 |
| `scene.batch` → `scene.mutate` | 1 | `scene.mutate` 增加 `scenes[]` 与原子开关 |
| `project.create` → `workspace.batch + scene.create + project.setting` | 1 | 现在只是三步的糖；LLM 会话已有暂存 |
| `runtime.stats` + `runtime.profile` | 1 | `frames=0` 返回即时，`frames>0` 返回聚合 |
| `logs.query` + `logs.file` | 1 | `source=memory|file`（G253 已完成） |
| `audio.layout` → `audio.mutate` | 1 | `save_layout/load_layout` 动作 |
| `runtime.run` 的 `capture` 参数 | 0 | 统一走 `runtime.capture` |

这些都要改 `specs/tools/*.toml`、实现、golden test 和文档，属于下一轮契约变更；本轮只记录，不动。

## 6. 防回潮闸门

新增 `tools/check-team-scopes.py`，已接进 `tools/check.py` 的第 3 步。它解析 `team_policy.cpp` 的 23 个 `add_job`，对每个岗位展开 allow，遇到以下任一情况直接失败：

- 同一岗位重复写同一个 pattern；
- 具体工具已被本岗位的通配符覆盖（例如 `workspace.*` + `workspace.diagnostics`）；
- pattern 匹配不到任何工具；
- 有工具无法被任何岗位触达。

本次输出：`23 roles, 128 tools, 128 reachable`，并逐岗打印 schema 数，改 allow 时能当场看到额度变化。

## 7. 验证

| 项 | 结果 |
|---|---|
| 构建 | `module_agent_enabled=yes`，SCons 通过（73 秒） |
| `tools/check.py` | layout / 128 tools 12 caps / team scopes / 182 Python files 全 OK |
| G168 | `G168_CHECKS=56`、`G168_FAILURES=0`、`G168_RESULT=PASS`；`G168_ROLE_COUNTS` 与上表一致 |
| G161 | `G161_CHECKS=250`、`G161_MOCK_REQUESTS=23`、0 失败 |
| G167 | `G167_CHECKS=190`、`G167_MOCK_REQUESTS=47`、0 失败 |

证据：`docs/evidence/g249/tool-scope.txt`。
