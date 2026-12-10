# 248. 岗位子代理团队

> 目标：父代理只负责和用户聊需求、拆边界、验收；具体工程改动按**真实游戏岗位**派给子代理。不是启动 23 个常驻模型，而是准备 22 个可召回的岗位成员，按任务 spawn，空闲即回收。
>
> G253 后工具面 126（`logs.file` 并入 `logs.query source=file`；G252 已把 `agent.list` 并入 `agent.team status`），`orchestrator` 26；文中 128 是 G250 快照。

## 1. 架构

```
用户
 │
 └─ 主代理 orchestrator（项目负责人）
     ├─ 自己调用：只读查询、任务计划、试玩验收、团队状态
     └─ agent.team
         ├─ catalog：22 个岗位成员的紧凑目录（只有 name/label/description）
         ├─ spawn：立即派 1..4 个岗位子代理
         ├─ enqueue：最多 16 个排队任务，空闲成员自动领取
         └─ approve：逐次批准子代理的写入
```

父代理的工具面仍是 `agent.*`、`task.*`、只读查询、`playtest.run`、`editor.open/view` 等；它没有 `workspace.apply_patch`、`scene.mutate` 这类直接写工具。写入必须经过岗位子代理，并由父代理批准，避免“主代理绕过角色自己改”。

## 2. 23 个岗位（4 条汇报线）

角色总数 23：1 个项目负责人 + 22 个成员。去掉学习型通用岗、其他引擎客户端岗和 AI 专项岗；重叠职责按“谁真正产出并验收这个产物”合并。完整 allow 列表是唯一权威，在 `engine/modules/agent/core/team_policy.cpp` 的 `_load_game_preset()`；下表只列关键项。

### 2.1 项目负责人线（5）

| 角色 id | 中文 | 负责范围 | 关键工具 |
|---|---|---|---|
| `orchestrator` | 项目负责人 | 对用户和交付负责：澄清目标、拆范围、按岗位派工、审批写入、最终验收；不直接改工程 | `agent.*`、`task.*`、`engine.build`、`test.run`、只读查询、`editor.open/view` |
| `qa` | 测试（QA） | 功能/回归/玩法用例、日志与运行时状态、复现证据 | `test.run`、`playtest.run`、`runtime.*`、`debug.*`、`logs.*` |
| `performance` | 性能与兼容性测试 | 帧率、CPU/GPU、内存、加载、目标设备瓶颈与预算；只读 | `runtime.*`、`playtest.run`、`test.run`、`debug.*`、`logs.*`、`engine.classdb` |
| `release` | 构建与发布 | Godot 导出预设、包体/版本/签名、平台要求、构建日志 | `export.*`、`project.*`、`engine.build`、`workspace.*`、`git.*` |
| `localization` | 本地化 | 翻译表、术语、导入导出与回读 | `localization.*`、`resource.*`、`workspace.*` |

### 2.2 主策划线（5）

| 角色 id | 中文 | 负责范围 | 关键工具 |
|---|---|---|---|
| `designer` | 主策划 | 系统框架、玩法规则、版本范围、设计验收；系统策划与任务策划并入本岗位 | `workspace.*`、`resource.mutate/save`、`playtest.run` |
| `combat` | 战斗策划 | 技能、命中、伤害、状态、敌我行为与战斗节奏 | `scene.*`、`physics.mutate`、`script.*`、`runtime.*`、`playtest.run` |
| `numeric` | 数值策划 | 成长曲线、掉落、消耗产出、平衡仿真与数值验收 | `resource.*`、`curve.mutate`、`script.*`、`runtime.stats/profile`、`playtest.run` |
| `level` | 关卡策划 | 场景、白盒、瓦片/网格地图、导航、光照氛围、可走性截图 | `scene.*`、`tilemap.*`、`tileset.mutate`、`gridmap.*`、`navigation.*`、`physics.mutate`、`runtime.capture` |
| `narrative` | 文案策划 | 主线/支线、对白、世界观、本地化文本、对话资源 | `workspace.*`、`localization.*`、`resource.mutate/save` |

### 2.3 主美术线（9）

| 角色 id | 中文 | 负责范围 | 关键工具 |
|---|---|---|---|
| `art` | 主美术 | 视觉风格、资源规范、美术验收；统筹图像/材质/着色器/网格/骨骼/粒子/主题 | `image.*`、`material.*`、`shader.*`、`mesh.*`、`particles.*`、`theme.*`、`engine.render` |
| `concept` | 原画（概念设计） | 文字需求转视觉方案，产出概念图、色稿、资源规范 | `image.*`、`resource.*`、`workspace.*` |
| `model-3d` | 3D 角色 | 角色高模/低模、UV、材质、骨骼与蒙皮，导入引擎并检查规格 | `mesh.*`、`skeleton.mutate`、`material.*`、`resource.*` |
| `environment` | 3D 场景与地编 | 场景资产、搭建、布光、摆放与性能检查 | `scene.*`、`tileset.mutate`、`world.*`、`navigation.*`、`physics.mutate`、`resource.*` |
| `ui` | UI 与 UX 设计 | HUD、菜单、控件布局、焦点、输入映射、可访问性 | `scene.*`、`theme.*`、`script.*`、`project.input`、`project.setting`、`runtime.ui/input` |
| `animation` | 动画 | 动画资源、播放/混合、AnimationTree、骨骼与时间轴 | `animation.*`、`curve.mutate`、`scene.mutate`、`resource.mutate/save`、`skeleton.mutate`、`runtime.animation`、`editor.view` |
| `vfx` | 特效（VFX） | 粒子、材质、着色器、网格特效、后处理与场景氛围 | `particles.*`、`material.*`、`shader.*`、`mesh.*`、`engine.render` |
| `tech-art` | 技术美术（TA） | Shader、材质、粒子、LOD、后处理、渲染预算 | `material.*`、`shader.*`、`particles.*`、`gi.*`、`runtime.profile` |
| `audio` | 音频设计 | 音频总线、播放器、效果器、交互触发、混音验证 | `audio.*`、`runtime.audio`、`runtime.stats` |

### 2.4 主程序线（4）

| 角色 id | 中文 | 负责范围 | 关键工具 |
|---|---|---|---|
| `program-lead` | 主程序 | 技术方案、程序排期、架构与 Code Review；实现玩法脚本、工程配置、构建与测试 | `workspace.*`、`script.*`、`project.*`、`engine.classdb`、`engine.build`、`test.run` |
| `godot` | Godot 游戏开发 | 从场景/脚本到可运行构建，实现玩法、UI 接入、输入、资源和工程配置 | `workspace.*`、`script.*`、`project.*`、`scene.*`、`engine.build`、`playtest.run` |
| `engine-dev` | 引擎与图形渲染开发 | ClassDB、渲染管线、编辑器扩展、项目配置、构建/重载与底层问题 | `engine.*`、`project.*`、`editor.*`、`workspace.*` |
| `server` | 服务端开发 | RPC、状态同步、权威服务器、延迟/重连与多人测试 | `script.*`、`project.*`、`runtime.*`、`engine.classdb` |

### 2.5 合并与排除

- 合并：`system` → `designer`（主策划）；`quest` → `designer` / `narrative`；`production` → `orchestrator`；`economy` → `numeric`；`game-ui` → `ui`；`engineer` → `program-lead`；`network` → `server`。
- 移出执行层：`liveops` 运营不再常驻团队，需要时作为只读顾问派一次性任务。
- 不注册：6 个“通用基础”学习岗、UE5/Unity 客户端岗、11 个 AI 专项岗；这些不是 Godot 交付岗位，保留为外部知识或项目自定义角色。
- 参考 `MbNext-master` 的 54 人游戏团队时，只取“产出/验收 Godot 工程产物”的执行岗位，不把知识型角色直接变成工具 Agent。

### 2.6 共享、域包与专属

岗位的工具授权不再写 23 份扁平 allow，而是三层组合：

- **共享基线 9 个**：`workspace.read/search/symbols/diagnostics`、`project.query`、`editor.view`、`task.plan/status/verify`，每个岗位自动获得；
- **共享域包 54 个**：如 `read.git`、`read.asset`、`write.asset`、`write.scene`、`runtime.control`、`asset.visual`，按 2–22 个岗位的覆盖范围命名；
- **专属包 6 个**：`exclusive.agent`→`orchestrator`、`exclusive.animation`→`animation`、`exclusive.audio`→`audio`、`exclusive.editor.ui`→`engine-dev`、`exclusive.export`→`release`、`exclusive.gi`→`tech-art`；非 owner 引用会被闸门拒绝。

每个工具恰好只有一个归属，23 个岗位的有效工具集与改造前快照逐项相等。详见 [250-shared-exclusive-tools.md](250-shared-exclusive-tools.md)。

## 3. 父代理如何路由

1. 先和用户确认目标、范围和验收。
2. 需要看现状时，父代理直接调用只读工具（`scene.query`、`workspace.read`、`resource.query`、`playtest.run` 等）。
3. 需要改工程时，先调 `agent.team action=catalog` 拿紧凑目录；目录只返回岗位名、中文标签、职责，不返回 22 份完整 allow 列表，避免上下文被工具白名单撑爆。
4. 一个子任务只选一个主岗位；跨岗位任务拆成多个子任务，例如“场景搭白盒”给 `level`，“角色资产导入”给 `model-3d`，“跑通关”给 `qa`。
5. 只读子任务用 `agent.spawn` 或 `agent.team action=spawn`（不传 `write`）。需要写入时，任务对象带 `write: true`、`write_tools`、`write_paths`，父代理收到待批准后用 `agent.team action=approve` 逐次批准。
6. 子代理返回后，父代理回读状态、检查证据、跑 `task.verify`，再向用户总结；不能把子代理的“已完成”直接当成验收。

## 4. 权限与边界

- 父代理 `orchestrator` 没有直接写工具；它的 `agent.*` 只负责组队和审批。
- `agent.spawn` 仍是只读语义；受控写入只走 `agent.team` 的 `write: true` 任务。
- 每次写入都要父代理批准；子代理自己的“总是允许”偏好不能越过团队审批。
- 子代理角色不能是 `orchestrator` 或 `admin`；团队一次最多 4 个运行中、全局保留 32 条子代理记录、队列最多 16 项。
- 23 个岗位是“可召回角色”，不是 23 个并发 LLM；实际并发仍受上述预算限制。全局保留上限从 16 提到 32、团队历史窗口从 20 提到 32，是为了容纳 22 名成员并保留首名成员的工具轨迹；否则第 17–22 名岗位会被静默拒绝。

## 5. 验收

- `agent.team action=catalog`：返回 22 个成员、中文标签、职责，且不含 `allow` 数组。
- G161 夹具：`policy_role_count=23`、`roster_member_count=22`、`team_tool_catalog_count=22`、`workbench_roster_cards=23`、`workbench_role_count=23`；22 名成员逐个检查“至少 2 个该有工具 + 1 个不该有工具”，再按 6 批（4+4+4+4+4+2）各派一次只读任务并收报告；最终 250 项检查、23 次 mock 请求、0 失败。另做全量静态展开：128 个工具、0 个未知 allow 模式、0 个重复工具、0 个游戏团队不可达工具；`curve.mutate` 归数值/动画，`physics.mutate` 归战斗/关卡/场景，`tileset.mutate` 归关卡/场景。
- 工具范围与额度（G168，2026-12-08）：22 个成员岗位实际可见工具 25–66 个（`animation` 29、`art` 46、`godot` 66、`ui` 43 等），全部落在本岗位 `allow` 内，且严格小于全量 128 个；G161 新增 `child_tool_schemas_scoped`，用 `LlmAgent.tool_schema_count` 证明子代理请求里的工具 schema 也不是全量。G168 探针 71 项、Python required 63 项、0 失败，证据 `docs/evidence/g248/g168-tool-gaps.txt`。随后 G249 又裁掉 42 个授权槽（20 个领域槽 + 22 个 `task.cleanup`），见 [249-tool-scope-audit.md](249-tool-scope-audit.md)。G250 把这些 allow 改成“9 共享 + 60 域包”组合（54 共享 / 6 专属），有效集快照 diff 0，见 [250-shared-exclusive-tools.md](250-shared-exclusive-tools.md)。
- 子代理提示词会先去掉角色描述自带的句号和与标签不一致的旧短名，再套模板，因此不会再出现 `。。` 或“测试（QA）：职责：测试：……”这种重复。
- G163 工作模式回归：游戏模式 22 个成员、引擎模式提示词、`catalog` 路由均通过；最终 61 项检查、0 失败。
- 23 岗位复验（2026-12-08，G168 补工具之前）：G161 234 项、G163 61 项、真实模型 `--team` `REAL_FAILURES=0`；证据 `docs/evidence/g248/roles23.txt`。验证前修了两处容量缺陷：宿主保留子代理上限 16→32、团队历史窗口 20→32；否则完整 22 人队伍的第 17–22 名岗位无法被派出/回读。
- Headful 截图（2026-12-08，22 成员矩阵）：`docs/evidence/g248/g161-team-roles22-matrix.png` 显示“岗位目录（23）”、已派出 22、历史 22、22 名完成成员与主策划详情；`g161-report-roles22-matrix.png` 的汇总报告显示“成员：22 人 · 完成 22”；`g161-chat-roles22-matrix.png` 显示对话内展开主策划子代理后的任务、结论、`workspace.read` 工具行、步数和关闭按钮。
- 真实模型 `tests/real_model_e2e.py`（2026-12-08，本机网关 `http://127.0.0.1:3425/v1`，`auto/deepseek-v4.1-flash`）：
  - 7 个基础用例（不带 `--team`）：`REAL_FAILURES=0`、`REAL_RESULT=PASS`；基础夹具不再常驻 `.agent/team_policy.json`，所以 create/rotate/long 仍按“父代理直接调工具”验收。
  - `--team` 用例：探针在该用例开始时写入 `godot-game-team` / `orchestrator` 策略并 `team_policy_reload()`，前 7 个用例仍无策略。父代理先 `agent.team action=catalog`，再 `spawn` 一名 `designer`，探针从团队历史与子代理 `recent_tools` 独立核对 `workspace.read` 和项目名。`team_policy_loaded`、`team_parent_tool`、`team_answer`、`team_history`、`team_status`、`team_child_answer`、`team_child_tools`、`team_child_read` 全 PASS。
  - 子代理 `recent_tools` 此前在持久化时丢失：`ChatStore::_sanitize_team()` 没白名单该字段；已补上限 24 条的清洗，`LlmAgent` 的最近工具环也从 8 提到 24，避免父代理先 `agent.team`、后连续 `agent.wait` 时早期派工调用被挤出。

### 5.1 UI 信息架构

早期版本把角色全部摊成 2 列卡片，右栏首屏被“待命”卡占满，子代理状态又只在团队页可见。现在改成两层：

| 位置 | 默认显示 | 何时展开 |
|---|---|---|
| 对话流末尾 | “团队活动”内联卡：运行中/完成/失败、步数、工具数、耗时、任务或结论，最多 8 行 | 有子代理运行或最近完成时自动出现 |
| 对话内详情 | 点某一行或“详情”后，在该行下方展开子代理面板：任务、结论、最近 5 次工具（名称、成功/失败、耗时）、步数、权限和错误；带“关闭” | 用户主动点开；面板不挤占团队页，也不需要切标签 |
| 团队页顶部 | “团队动态”：只列运行、排队、待批准和最近完成/失败的成员 | 始终显示；空团队给出一句派工提示 |
| 团队页目录 | “岗位目录（23）”按钮 | 用户主动展开后才显示 23 张角色卡；汇总报告模式自动隐藏 |

### 5.2 逐岗位真实写验收（G167）

G161 证明“该看到的工具可见、不该看到的不可见”，但不证明 22 个岗位的写工具能真正落到工程状态。G167 给每个成员分配一个与其职能相关的代表写工具，由 mock 模型发起调用，父代理逐次批准，再由探针独立读回；不是看子代理自述。

| 岗位 | 代表写 | 独立读回 |
|---|---|---|
| `qa` | `task.plan` | `task.status` 的 title |
| `performance` | `logs.clear` | 子代理 `recent_tools` 成功 |
| `release` | `project.input` | `InputMap.has_action("g167_release")` |
| `localization` | `localization.mutate` | `Translation.get_message("G167_LOC")` |
| `designer` | `workspace.batch` | `res://g167_out/designer.txt` 内容 |
| `combat` | `scene.mutate` | 场景根下 `G167Combat` |
| `numeric` | `curve.mutate` create + save | `res://g167_out/numeric_curve.tres` |
| `level` | `scene.mutate` | 场景根下 `G167Level` |
| `narrative` | `workspace.batch` | `res://g167_out/narrative.txt` 内容 |
| `art` | `theme.mutate` | 新 Theme 的 Button `font_color` |
| `concept` | `image.mutate` create + save | `res://g167_out/concept.png` 非空 |
| `model-3d` | `mesh.mutate` create + save | `res://g167_out/model.res` 可加载 |
| `environment` | `scene.mutate` | 场景根下 `G167Environment` |
| `ui` | `theme.mutate` | 现有 `res://ui/theme.tres` 的 Button `font_color` |
| `animation` | `animation.mutate` | `AnimationPlayer.has_animation("G167Clip")` |
| `vfx` | `particles.mutate` | `Sparks.emitting` |
| `tech-art` | `material.mutate` | `res://g167_out/ta_material.tres` 可加载 |
| `audio` | `audio.mutate` | `AudioServer.get_bus_index("G167Audio") >= 0` |
| `program-lead` | `workspace.batch` | `res://g167_out/program.txt` 内容 |
| `godot` | `script.run` | 脚本写出的 `res://g167_out/godot.txt` 内容 |
| `engine-dev` | `project.input` | `InputMap.has_action("g167_engine")` |
| `server` | `workspace.batch` | `res://g167_out/server.txt` 内容 |

- 6 批派发：4+4+4+4+4+2，符合单父代理最多 4 个并发成员的上限。
- 每个待写工具都必须出现在 `llm_subagents` 的 `pending_write` 中，父代理 `llm_team_approve` 后才执行；`task.plan` 虽不在显式 `write_tools`（能力是 `task.write`），仍进入同一个审批门。
- 最终：`G167_MOCK_REQUESTS=47`、探针 268 项检查、Python required 190 项、`G167_FAILURES=0`、`G167_RESULT=PASS`；证据 `docs/evidence/g248/g167-writes.txt`。
- 这一步补上了 G161 的盲区：可见 ≠ 可写，可写 ≠ 能落盘；G167 每个岗位都至少产生一次可读回的真实状态变化（`performance` 的 `logs.clear` 是唯一没有持久产物的只读型岗位，以工具成功为准）。

### 5.3 工具缺口补齐（G168）

G167 证明了“每人至少有一次写”，但审计发现三类岗位工具还不够真实：`godot` 没有场景写、`animation` 不能建播放器/存动画资源/改骨骼、`art`/`vfx`/`tech-art` 不能直接创建或校验 Shader。G168 补齐：

| 工具 | 能力位 | 用途 |
|---|---|---|
| `project.setting` | `editor.control` / T2 / 确认门 | 通用工程设置写入 `project.godot`；读取走 `project.query include_settings=true`，避免读操作也弹确认 |
| `shader.query` | `resource.read` / T1 | 读 `.gdshader`/`.gdshaderinc`、shader_type、uniform 列表 |
| `shader.validate` | `resource.read` / T1 | `ShaderPreprocessor` + `ShaderLanguage` 前端校验，返回错误行与 include 位置 |
| `shader.mutate` | `resource.write` / T2 / 确认门 | 创建/覆盖文本 Shader 与 ShaderInclude，先校验后落盘，读回字节比对 |

岗位 allow 同步调整为：`godot` 获得 `scene.query/mutate/create/save/open`；`animation` 获得 `scene.mutate`、`resource.mutate/save`、`skeleton.mutate`；`art`/`vfx`/`tech-art` 获得 `shader.*`；`ui` 获得 `project.setting`。工具面 124→128，能力位仍 12。

G168 真机探针（`tests/g168_tool_gaps.py`）覆盖：project.setting 的 dry-run/确认/落盘/`project.query` 回读/拒绝 `autoload/`；shader 的有效代码、错误行、include 模式、创建/覆盖保护/保存/读回/无效代码拒绝。结果 `G168_CHECKS=71`、`G168_FAILURES=0`；22 个岗位可见工具 25–66 个，全部不超过本岗位 allow，且都没有拿全量 128 个 schema。证据 `docs/evidence/g248/g168-tool-gaps.txt`。

## 6. 取舍

- 不把 23 个岗位做成常驻进程：常驻会带来 23 份上下文、23 份预算和 23 份模型连接，和“按需派工”的目标冲突。
- 不按“一个工具一个 agent”拆：工具族数量会继续涨，角色应跟岗位责任走；岗位边界稳定，工具白名单可以调整。
- 不保留空壳/知识型 Agent：没有工程产物或验收动作的角色不进入执行 roster；需要知识时由只读顾问或文档提供。
- 不新增独立“路由工具”：`agent.team action=catalog` 已经是最小路由入口，避免再增加一个父代理必须记住的工具。
