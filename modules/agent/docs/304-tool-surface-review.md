# 304 工具面与岗位面复核

这份文档回答三个问题：现有 170 个工具里哪些在做同一件事、真正缺的是什么、要不要加岗位。结论按“改不改得动现有知识层”排序，不按好看排序。

## 1. 现状（实测数字）

| 项 | 数 | 来源 |
| --- | --- | --- |
| 工具 | 170 | `register_tools.cpp` 的 `def.name` |
| 能力位 | 15 | `def.capability` 去重 |
| 工具族 | 50 | 名字前缀 |
| 岗位 | 23 | `core/team_policy.cpp` 的 `add_job` |
| 常驻 schema | 26 | `llm_agent.cpp:1089` `_is_core_tool_name` |
| 摘要总长 | 18374 字符 | 平均每工具 108 字符 |
| 平均参数 | 5.3 个 | 最多的是 `image.mutate` 25 个 |

两个结构性事实：

- **170 不是一次性塞进上下文的**。常驻只有 26 个（workspace/scene/resource/task/agent），其余走 `tool_search` 按需加载（`llm_agent.cpp:963`）。所以新增工具的成本主要在“多一个可能选错的东西”，不在 token。
- **50 个族里有 30 个只有 1–2 个工具**，15 个族是 `query` + `mutate` 成对。也就是说工具面不是“摊得开”，而是“碎”。

## 2. 重复行为（按危害排序）

判定标准用的是 Anthropic 那条：**选择标准说不清就合并**，能说清就把标准写进描述。

### 2.1 引擎调用有四个入口

`engine.call`（实例化+调方法）、`engine.static`（不实例化调静态）、`engine.expression`（求值 GDScript）、`engine.object`（action=call）。同一个“调引擎方法”有四种写法，模型每次都要先判该用哪个。

**建议**：`engine.call` 加 `static: bool`，把 `engine.static` 折进去；`engine.object` 去掉 `call`（它该管“持久对象生命周期”，不该管“调一次”）；`engine.expression` 保留（它是唯一能写多语句的）。

### 2.2 ProjectSettings 两个入口

`project.setting` 与 `engine.settings`（`scope=project`）都能读改 `project.godot`。这是明确的重复，且两边保存/确认语义不同（`engine.settings` 的 set 带确认与 save）。

**建议**：`project.setting` 只留 `action=create`（引导空项目），读写全部指向 `engine.settings`。

### 2.3 资源对象两套 API

`resource.query/mutate/save/release`（会话租约）与 `engine.object`（`kind=resource|noderesource`，持久 handle）。两边都能建资源、读属性、写属性。

**建议**：文件里的资源一律走 `resource.*`；`engine.object` 只留 editor/singleton/live node 三类。在 `engine.object` 描述里写死“不要把 resource 当 kind 用”。

### 2.4 图像绘制两套

`image.mutate` 有 stroke/shape/fill/fill_rect/resize/flip/undo/redo/save；`canvas.edit` 有同一套再加 text/gradient/layers/stamp。做同一件事的两条路。

**建议**：`image.mutate` 收缩为“已有图片的格式/像素级操作（convert/mipmaps/set_pixels/crop/flip/resize/save）”，绘制类动作只留 canvas。当前两边都保留绘制，等于让模型猜“哪个不会丢精度”。

### 2.5 导入四件套

`resource.import_settings`（改 importer 参数 + 触发导入）、`resource.import_queue`（scan/reimport）、`resource.import_status`（轮询 task）、`font.mutate`（改 `.import` 再触发重导）。四件事其实是一条流水线。

**建议**：并成 `resource.import`，`action=settings|trigger|status|scan`；`font.mutate` 只保留 font 专属校验（antialiasing/hinting/MSDF 的合法组合），触发重导复用 `resource.import`。

### 2.6 三套回滚

`changes.keep|revert`（会话暂存）、`git.checkpoint|restore`（检查点 ref）、`editor.undo`（编辑器撤销栈）。三套都对，但“revert”和“restore”两个词在描述里都没有说边界。

**建议**：不合并（层级不同），但在一处写清决策树：改错了还没 keep → `changes.revert`；已 keep 想回退 → `git.restore`；编辑器里手滑 → `editor.undo`；跨会话 → `git.checkpoint`。这段应该进 playbook，不是进 170 条描述。

### 2.7 运行游戏两种

`editor.run_state`（编辑器内跑当前场景）与 `runtime.run`（独立进程 + 控制通道）。只有后者能输入、截图、读对象。

**建议**：`editor.run_state` 收缩为只读状态（is_playing/当前场景），启动交给 `runtime.run`。现在的状态是模型可能用 `editor.run_state` 启动，然后发现 `runtime.input` 说“没有活动 run”。

### 2.8 七个“类型化属性设置器”

`world.query/mutate`、`physics.query/mutate`（只 layers/masks/shape disabled）、`particles.query/mutate`、`video.query/mutate` —— 共 7 个工具，能力都是“读写某类节点的属性”，`scene.query` + `scene.mutate` 已经覆盖；`world.mutate` 建 Environment 也能被 `resource.mutate` 覆盖。

**建议**：`video.*`、`particles.*`、`world.*`、`physics.mutate` 折进 `scene.mutate`（属性名写进描述）。保留有专属知识的：`theme.*`（StyleBoxFlat 构造）、`material.*`（shader uniform + 预览）、`tilemap/gridmap.*`（cell 语义）、`animation.*`（keyframe 语义）、`physics.query`（raycast/sweep 需要物理空间，scene.query 做不到）。

### 2.9 测试三条路

`test.run`（跑一个 GDScript 的一个方法）、`exec.run`（可以自己起 `godot --headless`）、`playtest.run`（声明式输入+断言）。三者边界没有任何一处写清。

**建议**：写成一句话——“单元/脚本级用 `test.run`，玩法/输入/画面用 `playtest.run`，`exec.run` 只用于构建与外部工具”。同时给 `test.run` 补测试框架适配（见 3.3）。

### 2.10 编辑器/运行时镜像对（保留）

`animation.playback` vs `runtime.animation`、`audio.playback` vs `runtime.audio`、`script.run` vs `runtime.script`。这三对是**有意的**：同一能力作用在两个 host 上。问题只是名字看不出 host 差别。

**建议**：不动名字，在描述首句加“编辑器内”/“运行中的游戏”。

## 3. 真缺口

按“现在完全做不到”筛，不是“做起来麻烦”。

### P0-1 节点路径与场景引用完整性（全库零实现）

`scene.mutate` 可以改名/删节点，但 `.gd` 里的 `$HUD/Label`、`get_node("Player/Body")`、`%UniqueName`、以及 `.tscn` 里的 NodePath 不会跟着变，运行时才报 `Node not found`。grep 全库没有任何一处解析这些路径（`node_path_check` 零命中）。

这是 agent 在 Godot 里**最容易造成的静默破坏**：一次改名，十个脚本在运行时才炸。

做法：`workspace.diagnostics` 加一种 `mode=references`（或新 `scene.validate`）：扫 `.gd` 的 `$...` / `get_node("...")` / `%Name` 与 `.tscn` 的 `NodePath("...")`，把字面路径解析到目标场景树（含实例化子场景的根），输出“文件:行 → 断在第几段”。纯静态，不需要跑游戏。

### P0-2 视觉回归（能存图，不能比图）

`runtime.capture`、`playtest.run` 的 `capture` step 都能出 PNG，但没有对比工具。UI/主题/布局改动只能靠人看截图，改完是不是“只动了该动的地方”无法自动判定。

做法：`image.compare`（`a`、`b`、`threshold`、`output`）：返回差异像素占比、最大差异包围盒、可选 diff 图。有了它，`playtest.run` 就能做“改前 baseline / 改后 compare”的回归断言。

### P0-3 项目记忆只能读不能写

`.agent/design.md`、`style.md`、`assets.toml`、`decisions.log` 由 `AgentHost::design_memory()`（`agent_host.cpp:5080`）读进上下文，但没有任何工具能写。agent 想留“为什么这么定”，只能 `workspace.write` 整文件覆写——把上一条决策冲掉。

做法：`memory.append`（`file=design|style|assets|decisions`、`text`、自动时间戳 + 会话 id），只允许 `.agent/` 下这四个文件，走 `changes` 暂存语义（可回退）。

### P1-1 本地化抽取

`localization.mutate` 只能写消息，不能从 `.gd`/`.tscn` 抽 `tr()`/`atr()`/`tr_n()` 再和现有 `.po` 做差集。漏翻是静默的。

做法：`localization.mutate` 加 `action=extract`：扫源文件取字面 key，返回 `missing` / `unused` / `changed` 三组。

### P1-2 输入动作使用扫描

`project.input` 能定义 action，但不能回答“代码里引用了哪些 action、哪些没定义”。这类错误在按下按键那一刻才崩。

做法：`project.input` 加 `action=audit`：扫 `Input.is_action_*("x")`、`event.is_action("x")`、`.tscn` 的 InputEventAction，和 InputMap 做差集。

### P1-3 测试框架适配

`test.run(path, method, args)` 只跑一个方法。真实项目用 GUT 或 GdUnit4，没有识别，也就没法出“逐用例结果”。

做法：`test.run` 先探测 `addons/gut`、`addons/gdUnit4`，有则走其 headless runner 并解析输出成 `{passed, failed, cases[]}`；没有则退回现有单方法语义。

### P1-4 孤儿资产扫描

`resource.references` 是单点反向查询。项目级“零入边资产”清单没有，而这直接决定出包体积。

做法：`resource.references` 加 `action=orphans`（全项目扫描 + 排除 `.import` 自动生成与 autoload 入口）。

### P2（可选）

- `engine.classdb` 缺“弃用/平台可用”标注，升级引擎时无法主动提示。
- 音频缺响度/峰值检查（SFX 进混音前的客观值）。
- `git` 缺分支操作——**不建议给**，agent 切分支的风险大于收益。

## 4. 网上同类工具面（抄什么、不抄什么）

| 项目 | 规模 | 它的强项 | 我们的判断 |
| --- | --- | --- | --- |
| Godot-MCP (IvanMurzak) | 25→42 工具 | RQL：`rql-query`/`rql-mutate`/`rql-schema` 一套 DSL 打通场景/资源/编辑器；skills 家族 | 不引入 DSL。我们的 `scene.*`/`resource.*`/`engine.object` + `skill.*` 已是等价物，多一层查询语言只会增加学习成本 |
| PurpleJelly Godot-MCP | 84 工具 / 16 类 | 剖析启停+帧数据、断点逐行步进、测试框架识别、资源 UID、截图 | 前两项我们已有（`runtime.stats action=script_*`、`debug.control` 的 `continue/next/step/out`）；后三项是缺口，见 3.3 / 3.4 |
| alexmeckes godot-mcp | 99 工具 / 13 类 | 场景/着色器/动画/InputMap/UI 全覆盖 | 覆盖面我们已超出；它的做法是“每个编辑器操作一个工具”，正好是我们要收的方向 |
| yanhuifair godot-mcp | 149 工具 / 7 类 | 编辑器 89 个工具，含性能与文件操作 | 数量不是目标。149 个工具里大量是“同一动作的不同粒度”，我们的 2.8 就是同一个毛病的小号版本 |

研究侧的支撑：工具集合里存在语义冗余时会同时引入歧义和上下文压力，合并后工具选择准确率提升 8.38%–38.6%（ToolScope, arXiv:2510.20036）；Anthropic 的工具设计指南也把“重叠工具会分散 agent 注意力”列为首要问题，并建议“选错工具的错误在动手之前就已经发生”。我们的 26 常驻 + `tool_search` 缓解了上下文压力，但没解决语义重复。

## 5. 岗位：加两个，别加五个

现有 23 岗把“做内容”的角色铺满了（设计/战斗/数值/关卡/叙事/美术/动画/特效/音频/UI/本地化/QA/性能/发布/服务端/引擎/Godot/程序/主程/协调）。缺的是两类：

**`tools`（工具与管线工程师）** —— 编辑器插件、导入规则、批处理脚本、构建脚本。现在的活被 `orchestrator`（不该写代码）或 `engine-dev`（管引擎本体）顺手做，谁都不专。工具面成熟：`workspace.*` + `exec.run` + `project.plugin` + `engine.build` + `resource.import_*`，不需要新工具。

**`security`（安全与合规）** —— 存档篡改、网络请求、密钥泄漏、沙箱越权、第三方包供应链。工具面：`net.fetch` + `sandbox.*` + `workspace.search` + `runtime.multiplayer`（读）+ `market.*`（校验 hash）。

**不加的三个**：`economy`（`numeric` 已覆盖数值经济）、`accessibility`（并进 `ui` 的自检清单，成本更低）、`analytics`（没有遥测工具，加了是空岗）。

## 6. 建议批次与风险

| 批次 | 内容 | 为什么先做 |
| --- | --- | --- |
| 1 | P0 三项：引用完整性、`image.compare`、`memory.append` | 纯增量，不动现有工具名，知识层零影响 |
| 2 | 重复清理：2.1/2.2/2.3/2.5/2.8 | 减歧义，但要动名字 |
| 3 | P1 四项：本地化/输入/测试框架/孤儿资产 | 都是“给已有工具加 action”，风险低 |
| 4 | 岗位：`tools` + `security` | 依赖 2、3 稳定后再加，否则技能里写的工具名会马上过期 |

**批次 2 的硬风险**：改名会打断 23 篇岗位 SKILL、13 篇 playbook、170 个工具的探针（g404/g409/g410/g411/g413 等）。必须走“别名期”：旧名保留但标 deprecated，`check.py` 报出新名，等知识层全部迁移完再删。否则这一层的知识资产会集体失效。