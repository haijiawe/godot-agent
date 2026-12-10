# G76：工具面补齐

> 后续：G77 在此之上补了 `debug.state/control`、`runtime.profile`、`script.format`，
> 工具面从 94 到 98；本页数字保留 G76 当时的状态，G77 见 `docs/83`。

> 解决的问题：v2 在 G75 之后有 67 个工具，场景/资源/动画/运行时已经够用，但按 Godot
> 引擎的完整工作流看仍有七类空洞：工程与导出、资源引用图与安全改名、3D 导航/物理/环境/
> 粒子、主题、本地化、测试与运行时性能、Git 与脚本重构。G76 不新增能力位，在这七条链上
> 各补一组高层工具，把产品工具面从 67 推到 94。

## 1. 范围与原则

G76 只做“编辑器里真实可执行”的工具，不把 v1 的 114 个单动作工具照搬回来：

- **按意图合并**：工程/资源/世界/主题/本地化都用 `query` + `mutate` 成对入口；
  只有导出、测试、Git 提交这种有独立确认/端点语义的动作单独成工具。
- **复用能力位**：仍为 12 个。工程查询走 `editor.read`，工程控制/导出/测试走
  `editor.control`，工程创建走 `workspace.write`；资源引用走 `resource.read`，
  改名/删除走 `resource.write`；世界读写走 `scene.read` / `scene.write`；
  主题/本地化走 `resource.read` / `resource.write`；Git 读走 `workspace.read`，
  提交走 `workspace.write`；脚本重构走 `workspace.write`。
- **默认只读**：新增写工具都声明 `dry_run`，危险动作进 T3 或要求确认门；
  默认 read-only 会话只多出 3 个 Git 只读工具，写工具仍不可见。
- **不执行任意 shell**：导出走 `EditorExport` / `EditorExportPlatform` / `EditorExportPreset`；
  Git 走受控 `run_git`，只允许固定的 status/diff/log/commit 子命令。

## 2. 工具面

新增 27 个工具，总数 94。域计数：

| 域 | 工具 |
|---|---|
| project | `project.query`（T1/editor.read）、`project.plugin`（T2/editor.control）、`project.create`（T2/workspace.write，确认门） |
| export | `export.preset`（T2/editor.control，editor-only）、`export.run`（T3/editor.control，editor-only，确认门） |
| asset | `resource.references`（T1/resource.read）、`resource.relocate`（T2/resource.write，确认门）、`resource.delete`（T2/resource.write，确认门） |
| navigation | `navigation.query`（T1/scene.read）、`navigation.bake`（T2/scene.write） |
| physics | `physics.query`（T1/scene.read）、`physics.mutate`（T2/scene.write） |
| world | `world.query`（T1/scene.read）、`world.mutate`（T2/scene.write） |
| particles | `particles.query`（T1/scene.read）、`particles.mutate`（T2/scene.write） |
| theme | `theme.query`（T1/resource.read）、`theme.mutate`（T2/resource.write） |
| localization | `localization.query`（T1/resource.read）、`localization.mutate`（T2/resource.write） |
| debug | `test.run`（T3/editor.control，editor-only） |
| runtime | `runtime.stats`（T1/runtime.read） |
| git | `git.status` / `git.diff` / `git.log`（T1/workspace.read，editor-only）、`git.commit`（T2/workspace.write，editor-only，确认门） |
| script | `script.rename_symbol`（T2/workspace.write，确认门） |

`T1 36 / T2 39 / T3 19`；editor 档位为只读 36、写 73、危险 94（不含测试探针）。

## 3. 实现要点

### 3.1 工程与导出

`engine/modules/agent/project/project_tools.{h,cpp}`：

- `project.query` 读项目名、主场景、渲染器、插件、导出预设数量与最近打开场景；
- `project.plugin` 扫描 `res://addons/*/plugin.cfg`，通过 `ProjectSettings` 的
  `editor_plugins/enabled` 启停，返回 `enabled` 与 `restart_required`；
- `project.create` 生成 `project.godot`、主场景与 `main.gd`。`main_scene` 支持子目录
  （如 `scenes/main.tscn`），拒绝绝对路径、`..` 和非 `.tscn`；目标已存在时直接
  `already_exists`，不做隐式覆盖；
- `export.preset` 读写 `res://export_presets.cfg`。`EditorExport::save_presets()` 是
  protected，所以配置由 `ConfigFile` 手写；`dry_run` 只构造预览字典并校验 option 键，
  不碰 live preset；
- `export.run` 走 `EditorExportPlatform::export_project`，无导出模板时回
  `export_unavailable`，不伪造安装包。

### 3.2 资源引用图与安全改名

`engine/modules/agent/asset/asset_tools.{h,cpp}`：

- 扫描 `tscn/tres/gd/gdshader/cfg/godot/json/txt/md/import/uid` 文本文件，提取
  `res://` 引用并反查引用者；目录递归跳过 `.`/`..` 和点开头目录，避免把
  `res://././...` 写进结果；
- `resource.relocate` 移动目标及其 `.uid`/`.import`，按 `res://old` 精确重写文本引用，
  目录按前缀重写；二进制只报告不重写；
- 移动失败时恢复已写文件并把目标移回；`update_references=false` 可以做纯移动；
- `resource.delete` 先查引用，未 `force` 时有引用就拒绝；
- 引用图与改名都限制在项目沙箱内，不允许 `..` 越界。

### 3.3 导航、物理、环境与粒子

`engine/modules/agent/world/world_tools.{h,cpp}`：

- `navigation.query` 列出 `NavigationRegion2D/3D` 与 `NavigationAgent2D/3D`；
- `navigation.bake` 复制旧 `NavigationMesh`/`NavigationPolygon`，在副本上同步 bake，
  再用 `navigation_mesh`/`navigation_polygon` 属性走一个 `UndoRedo` action 提交；
  `dry_run` 不 bake，`save=true` 才保存场景；
- `physics.query` 读 `CollisionObject2D/3D` 的 layer/mask/mode 与形状 disabled；
  `physics.mutate` 批量设置 layer/mask/disabled，整批单 action；
- `world.query` 读 `WorldEnvironment` 的环境资源与 `Light3D` 属性；
  `world.mutate` 批量改环境/灯光，整批单 action；
- `particles.query` 列出 GPU/CPU 2D/3D 粒子及 emitting/amount/lifetime；
  `particles.mutate` 批量改 emitting/amount/lifetime/one_shot，整批单 action。

节点解析先按实际场景根路径、再按 `/root` 树根、最后按 `/root/<root名>/` 后缀，
兼容编辑器根带 `@EditorNode...` 前缀的情况。

### 3.4 主题与本地化

`engine/modules/agent/theme/theme_tools.{h,cpp}`、`localization/localization_tools.{h,cpp}`：

- Theme 是 Resource，不是场景节点，所以 `theme.mutate` 返回 `undo_recorded=false`；
  `dry_run` 在 `duplicate(true)` 副本上应用，`save=true` 才写盘；
- `localization.query` 读当前 locale、`internationalization/locale/translations`
  列表与可选的消息键；`localization.mutate` 增删翻译资源、写/擦消息、切换 locale，
  消息写进 `Translation` 资源并保存。

### 3.5 测试与运行时性能

- `test.run` 包装现有的 `script.run`（同样 T3、editor-only），把脚本返回的
  `{passed, failed, failures}` 解释成测试报告；脚本本身仍负责断言；
- `runtime.stats` 走游戏端点 `runtime.stats`，返回 fps、帧时间、内存、节点数、
  draw calls、物理与导航计数；`runtime_manager` 只做转发，不在编辑器里伪造数据。

### 3.6 Git 与脚本重构

- `git.status` / `git.diff` / `git.log` 复用 `workspace/git_service.cpp` 的 `run_git`
  与 `repo_ready`，只读、带上限；`git.commit` 只 stage 显式 paths 并创建本地提交，
  不 push、不建 PR，需确认门；
- `script.rename_symbol` 只支持 GDScript：按单词边界替换，扫描时跳过 `#` 注释与
  `"..."` / `'...'` / 三引号字符串；C# 明确 `unsupported`；写入失败按逆序回滚。

## 4. 验收

`tests/g76_tools.py` 启真引擎（`--agent-write --agent-allow-danger`）跑 **85 项断言，
0 失败**。覆盖的是“真的写进去/真的读回来”，不是只看返回 `ok`：

| 链路 | 真机证据 |
|---|---|
| 导出预设 | 真实 upsert 写 `export_presets.cfg`；dry-run 预览变更且 live preset 原值不变；`export.run` 验证 dry-run、确认门、`can_export/missing_templates` |
| 工程创建 | 创建到临时目录，`scenes/main.tscn` 存在，`run/main_scene` 指向它；随后启动真实引擎输出 `PROJECT_READY` 且退出码 0 |
| 资源改名 | 真移动 `env.tres`、重写 `main.tscn` 引用、再移回；`update_references=false` 与 `resource.delete` 引用守卫生效 |
| 导航烘焙 | 夹具加 `MeshInstance3D` + `BoxMesh`，`after_polygons > 0`，`navigation.query` 回读多边形 |
| 物理/环境/粒子 | 真写 layer/mask/disabled、`light_energy=2.5`、`emitting=true` 并回读 |
| 主题/本地化 | `theme.mutate save=true` 后回读 `#102030`；`localization.mutate` 写 `WORLD` 消息后回读 key |
| 测试 | `test_sample.gd` 报 pass；`test_fail.gd` 报 `passed=false`、`failed=1`、`failures=["boom"]` |
| 脚本重构 | 跨 `actor.gd` + `helper.gd` 改名，`occurrences=4`；字符串 `"health"` 与注释 `# health` 不动 |
| Git/运行时 | `git.commit` 真建提交，status 变干净；`runtime.run` + `runtime.stats` 返回 fps/nodes |

回归：

| 套件 | 结果 |
|---|---|
| `g1_smoke.py` | 83 passed / 0 failed（契约探针 96 工具、read 36 / write 74 / danger 96） |
| `g2_smoke.py` | 103 passed / 0 failed |
| `g3_smoke.py` | 187 passes / 0 fails |
| `g64_fourteen_capabilities.py` | 43 passed / 0 failed |
| `g65_unified_object.py` | 69 passed / 0 failed |
| `c6_game.py` | 3/3（read-only 22 / write 39 / danger 48；Git 工具 editor-only，不进游戏进程） |
| `tools/check.py` | 94 tools / 12 capabilities / 90 Python files，`checks: OK` |
| `tools/gen-tool-specs.py --check` | 生成物最新 |

构建：`platform=windows target=editor accesskit=no d3d12=no module_agenthost_enabled=no
module_agent_enabled=yes -j6`，`EXIT=0`。

## 5. 边界

- **真实平台安装包未产出**：headless 没有导出模板，`export.run` 只验证到
  `can_export/missing_templates` 与确认门；要真包必须在有模板的机器上跑。
- **没有断点级 debugger / Profiler 专用工具**：`test.run` 是脚本测试运行器，
  `runtime.stats` 是运行时计数器快照，不是 debugger 协议。
- **Git 只做本地**：没有 push、PR、分支管理、作者/时间结构化日志；`git.log`
  只解析 `--oneline`。
- **脚本重构只做 GDScript 重命名**：没有 `script.format`，不改 C#。
- **`project.create` 不覆盖已有目录**：目标存在直接拒绝，避免误删用户工程。
- **资源改名只重写文本引用**：二进制资源不重写，只报告引用者；需要人工处理。
- **主题/本地化是资源级保存**：不进场景 `UndoRedo`，返回 `undo_recorded=false`。

## 6. 已知缺口

- `runtime.stats` 的 `navigation_ms` 依赖 `TIME_NAVIGATION_PROCESS`，在部分平台可能为 0；
- `project.plugin` 只验证配置持久化与 `restart_required`，没有在测试里重启并确认插件实际加载。
