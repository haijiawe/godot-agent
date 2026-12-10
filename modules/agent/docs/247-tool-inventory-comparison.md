# Godot MCP 工具面清单对照（2026-12-08）

> 历史快照：下表工具数为 121。当前 127 工具见 [290-tool-surface-audit.md](290-tool-surface-audit.md)。
>
> 初版审计快照 124；已对齐到当前 121（`project.setting`、`shader.*` 三件加入；`agent.list` 并入 `agent.team status`，`logs.file` 并入 `logs.query source=file`，`resource.import/scene.batch/project.create/runtime.profile/audio.layout` 分别并入 `resource.import_settings/scene.mutate/project.setting/runtime.stats/audio.query`）。下表的对照关系不受这些变化影响。

## 0. 先确认：我们是原生的

对。我们不是 MCP server：

- 工具以 `specs/tools/*.toml` 为契约，生成到 `engine/modules/agent/register_tools.cpp`。
- 调用在引擎进程内用 C++ 分发，操作对象是 `Variant` / `ObjectID` / `Resource`，不经过 Node、Python 或网络。
- 原生 Workbench、Agent 循环、审批、团队、任务状态都在同一个进程里。
- 外部 NDJSON 只是可选入口，不是 MCP。

下面的“他们”都是 MCP server：Claude Code / Cursor 通过 MCP 协议调用，工具执行在 Godot 编辑器插件、游戏内 autoload 或子进程里。

## 1. 数量口径

| 项目 | 工具数 | 计数单位 | 备注 |
|---|---:|---|---|
| 本仓库 | **121** | 工具；一个工具带多个 action | 24 个 spec 文件；12 个能力位 |
| Coding-Solo | **14** | 一个工具一个动作 | Node/TypeScript + Godot CLI/headless |
| Erodenn | **43** | 一个工具一个动作 | Node/TypeScript + 运行时 TCP bridge |
| NPGameDev | **113** | 工具；一个工具带多个 operation | 34 个常驻（含 2 个 meta）+ 79 个按需；150+ 操作；28 组 |
| Benjiarml | **81 族 / 1,820+ 操作** | 工具族 × operation | 代码里 77 个公开模块；README 称 81 族 |

工具数不能直接比：NPGameDev 和我们都把多个动作收进一个工具；Benjiarml 按“族 × 操作”计数。看“能干什么”比看数字更重要。

## 2. 我们的 121 个工具（全量）

按 `specs/tools/*.toml` 分组，括号内是工具数：

- **agent (4)**：`agent.spawn`、`agent.wait`、`agent.cancel`、`agent.team`
- **animation (6)**：`animation.query`、`animation.mutate`、`animation.tree_query`、`animation.tree`、`animation.tree_graph`、`animation.playback`
- **asset (7)**：`image.mutate`、`mesh.mutate`、`multimesh.mutate`、`curve.mutate`、`resource.references`、`resource.relocate`、`resource.delete`
- **audio (3)**：`audio.query`、`audio.playback`、`audio.mutate`
- **debug (3)**：`test.run`、`debug.state`、`debug.control`
- **editor (7)**：`editor.open`、`editor.selection`、`editor.undo`、`editor.ui_query`、`editor.ui_edit`、`editor.view`、`editor.ui_act`
- **engine (8)**：`engine.classdb`、`engine.call`、`engine.object`、`engine.quit`、`engine.settings`、`engine.render`、`engine.build`、`engine.relaunch`
- **gi (1)**：`gi.bake`
- **git (6)**：`git.checkpoint`、`git.restore`、`git.status`、`git.diff`、`git.log`、`git.commit`
- **localization (2)**：`localization.query`、`localization.mutate`
- **logs (2)**：`logs.query`（`source=memory|file`）、`logs.clear`
- **material (2)**：`material.query`、`material.mutate`
- **project (7)**：`project.query`、`project.input`、`project.autoload`、`project.plugin`、`project.setting`、`export.preset`、`export.run`
- **resource (6)**：`resource.query`、`resource.mutate`、`resource.save`、`resource.release`、`resource.import_settings`、`resource.import_status`
- **runtime (18)**：`runtime.run`、`runtime.input`、`runtime.capture`、`runtime.time`、`runtime.scene`、`runtime.step`、`runtime.command`、`runtime.object`、`runtime.ui`、`runtime.pick`、`runtime.wait`、`runtime.stats`、`runtime.multiplayer`、`runtime.xr`、`runtime.script`、`runtime.audio`、`runtime.animation`、`playtest.run`
- **scene (6)**：`scene.query`、`scene.mutate`、`scene.create`、`scene.open`、`scene.save`、`scene.signal`
- **script (3)**：`script.run`、`script.rename_symbol`、`script.format`
- **shader (3)**：`shader.query`、`shader.validate`、`shader.mutate`
- **skeleton (1)**：`skeleton.mutate`
- **task (4)**：`task.plan`、`task.status`、`task.verify`、`task.cleanup`
- **theme (2)**：`theme.query`、`theme.mutate`
- **tilemap (6)**：`tilemap.query`、`tilemap.mutate`、`tileset.mutate`、`mesh_library.mutate`、`gridmap.query`、`gridmap.mutate`
- **workspace (6)**：`workspace.read`、`workspace.batch`、`workspace.symbols`、`workspace.apply_patch`、`workspace.search`、`workspace.diagnostics`
- **world (8)**：`navigation.query`、`navigation.bake`、`physics.query`、`physics.mutate`、`world.query`、`world.mutate`、`particles.query`、`particles.mutate`

其中很多工具带 action。例如 `scene.mutate` 支持 add/remove/rename/reparent/duplicate/property/attach 等；`runtime.input` 支持键盘、鼠标、手柄、触摸；`engine.classdb` 支持 list/get/instantiate。

## 3. Coding-Solo 的 14 个工具（全量）

`launch_editor`、`run_project`、`get_debug_output`、`stop_project`、`get_godot_version`、`list_projects`、`get_project_info`、`create_scene`、`add_node`、`load_sprite`、`export_mesh_library`、`save_scene`、`get_uid`、`update_project_uids`。

它的定位很窄：启动编辑器/项目、读调试输出、用 headless GDScript 建场景/加节点/存场景、MeshLibrary 和 UID。没有实时编辑器 UI，没有动画/瓦片/音频/材质/运行时输入。

## 4. Erodenn 的 43 个工具（全量）

- 项目：`list_projects`、`check_project`、`get_project_files`、`search_project`、`get_scene_dependencies`、`get_project_settings`、`set_project_setting`
- 场景/节点：`create_scene`、`add_node`、`load_sprite`、`save_scene`、`export_mesh_library`、`batch_scene_operations`、`create_resource`、`set_resource_properties`、`delete_nodes`、`set_node_properties`、`get_node_properties`、`attach_script`、`get_scene_tree`、`duplicate_node`、`move_nodes`、`get_node_signals`、`connect_signal`、`disconnect_signal`
- Autoload：`list_autoloads`、`add_autoload`、`remove_autoload`、`update_autoload`
- 运行时：`launch_editor`、`run_project`、`switch_project`、`get_debug_output`、`stop_project`、`take_screenshot`、`simulate_input`、`get_ui_elements`、`run_script`
- Profiler：`profile_project`、`start_profiler`、`stop_profiler`
- 渲染：`render_movie`
- 校验：`validate`

它的特色是“零足迹”：运行时临时注入 bridge autoload，结束后清理；截图带像素统计/空帧判定；支持多项目会话、后台运行、attach 到已启动的游戏。

## 5. NPGameDev 的 113 个工具（按 28 组）

常驻核心覆盖场景、节点、脚本、项目设置、试玩、截图、输入、代码执行；其余按需展开：

`3d_tools`、`animation_authoring`、`asset_ops`、`audio`、`classdb`、`cleanup`、`debugger`、`editor_advanced`、`input_map`、`layer_naming`、`lsp_code_analysis`、`lsp_code_navigation`、`navigation`、`particles`、`path_editing`、`placeholders`、`procedural`、`resource_io`、`runtime_advanced`、`scene_advanced`、`scene_inheritance`、`signals`、`spriteframes`、`theme`、`tilemap`、`tileset`、`tileset_edit`、`user_data`。

常驻和按需工具里比较有代表性的：

`editor_save_scene`、`scene_open`、`scene_get_tree`、`scene_create`、`scene_query`、`scene_create_node`、`scene_delete_node`、`node_manage`、`node_get_property`、`node_set_property`、`node_set_script`、`node_call_method`、`control_set_layout`、`node_groups`、`autoload_manage`、`script_read`、`script_write`、`script_edit`、`script_check`、`signal_list`、`signal_manage`、`signal_emit`、`resource_load`、`resource_write`、`asset_list`、`asset_get_dependencies`、`asset_import`、`game_start`、`game_stop`、`runtime_screenshot`、`input_simulate`、`runtime_get_node_state`、`runtime_set_property`、`runtime_get_script_vars`、`execute_code`、`debug_state`、`debug_set_breakpoint`、`debug_continue`、`editor_get_console`、`editor_screenshot`、`scene_diff`、`scene_instantiate`、`save_read`、`save_write`、`save_delete`、`save_list`。

它还有 7 个 LSP 工具：`lsp_diagnostics`、`lsp_symbols`、`lsp_hover`、`lsp_project_diagnostics`、`lsp_completion`、`lsp_definition`、`lsp_references`。

## 6. Benjiarml 的 81 个工具族

代码里的公开模块（77 个）：

`animation_tree`、`animation`、`audio_effect`、`audio`、`autoload`、`batch`、`body`、`camera`、`character`、`cloud`、`compute`、`crypto`、`csg`、`curve`、`custom`、`dialogue`、`display`、`editor_settings`、`editor`、`export`、`filesystem`、`font`、`fsm`、`game`、`geometry`、`gi`、`gridmap`、`headless`、`http`、`input_event`、`input_map`、`joint`、`light`、`localization`、`material`、`mesh`、`multiplayer`、`nav_query`、`navigation`、`network`、`node`、`occluder`、`omni`、`parallax`、`particle`、`path`、`pck`、`physics_query`、`physics`、`plugin`、`profiler`、`project`、`recording`、`rendering`、`resource`、`save`、`scene`、`script`、`session`、`shader_global`、`shader`、`signal`、`skeleton`、`sprite`、`system`、`testing`、`texture`、`theme`、`tilemap`、`tileset`、`tween`、`ui`、`undo_redo`、`viewport`、`visual_shader`、`world`、`xr`。

它的特点是“长尾极宽”：对话、FSM、CSG、PCK、字体、可视化 Shader、录制回放、云/HTTP、加密、VR/XR 都有；另有 `omni_eval` 可执行任意 GDScript、`omni_manage` 做通用反射。代价是 Python + uv 桥，工具面也大。

## 7. 覆盖对照

`●` 覆盖较完整，`○` 有相近能力但不等价，`—` 没看到。

| 工作面 | 我们 | Coding-Solo | NPGameDev | Benjiarml | Erodenn |
|---|---|---|---|---|---|
| 场景/节点/信号 | ● | ○ | ● | ● | ● |
| 脚本编辑 | ● | — | ● | ● | ○ |
| GDScript 语义/LSP | ○（AST 诊断/符号） | — | ●（完整 LSP） | ○（校验/符号） | ○（validate） |
| 资源/导入 | ● | ○ | ● | ● | ● |
| 动画/AnimationTree | ● | — | ● | ● | — |
| TileMap/GridMap/TileSet | ● | — | ● | ● | — |
| 3D/物理/导航/粒子 | ● | ○ | ● | ● | — |
| 音频/材质/主题/Shader | ● | — | ●（主题/音频；Shader 较少） | ● | — |
| 编辑器 UI/截图 | ● | — | ● | ● | ○（游戏截图/UI 枚举） |
| 运行时/试玩 | ●（19 个） | ○（run/stop/log） | ● | ● | ●（43 个里的核心） |
| 确定性断言/任务证据 | ●（`playtest.run` + `task.*`） | — | — | — | — |
| 构建/导出 | ● | ○（仅 MeshLibrary） | — | ●（export/PCK） | ○（render_movie） |
| 工程设置/Autoload/InputMap | ● | ○ | ● | ● | ● |
| Git/工作区/补丁 | ● | — | — | — | — |
| 任务/团队/父子代理 | ● | — | — | — | — |
| 标准 MCP 接入 | — | ● | ● | ● | ● |
| 工具按需发现 | ○（角色/family 过滤） | — | ●（`discover_tools`） | — | — |
| 自定义工具扩展 | — | — | ●（GDScript 热重载） | ○（custom） | — |
| 多项目并行 | — | ○（列项目） | ●（registry） | — | ● |
| 截图空帧/像素统计 | ●（`stats`/`likely_blank` + 单点取色） | — | — | — | ● |
| 强制 UndoRedo/能力分级 | ● | — | ● | ● | ○ |

## 8. 一句话

- 场景、节点、脚本、资源、动画、瓦片、音频、材质、运行时这些“游戏开发主工作面”，我们和 NPGameDev/Benjiarml 基本都在同一张桌子上，Erodenn 偏运行时，Coding-Solo 只做最小闭环。
- 我们多出来的是 **任务/团队/Git/工作区/构建导出/确定性试玩**；他们多出来的是 **MCP 标准、LSP、扩展 API、按需工具发现、长尾引擎域、零足迹运行时**。
- 我们是原生工具层，不是 MCP server；这是两套不同的接入方式，不是同一个东西的两种皮肤。

## 9. 来源

- 本仓库：`specs/tools/*.toml`（121 个工具），`tools/check.py`。
- Coding-Solo：`Coding-Solo/godot-mcp` `1209744`，`src/index.ts`。
- Erodenn：`Erodenn/godot-mcp-runtime` `3b8a4f3`，`src/tools/*.ts`。
- NPGameDev：`NPGameDev/godot-mcp-server` `331fead`，`docs/tool-reference/README.md`；`README.md`。
- Benjiarml：`bebabinlarsson-blip/Godot-MCP` `ca83a58`，`src/godot_ai/tools/*.py`，`README.md`。
- 全部为本地源码审计，未安装运行这些 MCP server。
