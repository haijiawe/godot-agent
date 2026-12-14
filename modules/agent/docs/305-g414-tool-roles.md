# G414 工具面与岗位面落地

时间：2026-12-14。依据：`docs/304-tool-surface-review.md`。四批一次做完，全部有编译与探针证据。

## 一、新增三个工具（170 → 173）

| 工具 | 文件 | 作用 | 能力位 |
| --- | --- | --- | --- |
| `scene.validate` | `scene/scene_validate.{h,cpp}` | 静态解析 `.tscn` + `.gd`，把 `$Path`、`get_node()`、`has_node()`、`%Unique`、`[connection]` 两端解析到节点树；穿过 instance 的路径标 `unresolved_via_instance` 不误报；优先读会话暂存层 | `scene.read` |
| `image.compare` | `resource/image_compare.{h,cpp}` | 逐像素对比，返回 `diff_ratio`/`mean_delta`/`bbox`/`regions[]`，尺寸不同按变更处理，可写洋红 diff PNG | `resource.read` |
| `memory.append` | `memory_tools.{h,cpp}` | 只允许 `.agent/design.md|style.md|assets.toml|decisions.log`，带时间戳与会话前缀，重复拒写，走暂存语义 | `workspace.write` |

规格写在 `specs/tools/*.toml`，`register_tools.cpp` 由 `python tools/gen-tool-specs.py` 重新生成（生成物，禁止手改）。

## 二、四个探针扩展

- `localization.query action=extract`：扫 `tr(`/`atr(`/`tr_n(`/`atr_n(`，与已注册翻译做差集，给 `missing[]`/`unused[]`。
- `project.input action=audit`：扫 `is_action*("x")` 与 `action = &"x"`，与 `InputMap` 比对；`unused` 只报 `project.godot` 里真声明过的（不再倒出全部 `ui_*`）。
- `resource.references action=orphans`：一遍扫 `res://` token 建被引用集，与 shippable 资产差集，按字节降序，附运行时拼接路径的 caveat。
- `test.run action=detect|all=true`：识别 GUT / gdUnit4 并给出 runner 与命令行；`all=true` 逐个跑 `func run()` 并聚合。

## 三、重复行为：只做描述层收敛

复核文档列了 10 组重叠（引擎调用四入口、ProjectSettings 双入口、资源对象两套、画图两套、导入四件套、三套回滚、运行游戏两条、7 个类型化设置器、测试三条路、编辑器/运行时镜像对）。改名会同时打断 25 篇岗位 SKILL、13 篇 playbook 和多个探针，所以本轮**不动工具名**，在 `specs/tools/*.toml` 的 summary 里写清"哪条是正路"：

- `engine.call` → 静态方法用 `engine.static`，多语句用 `engine.expression`；
- `engine.object(kind=resource)` → 文件里的资源走 `resource.*`；
- `project.setting` ↔ `engine.settings(scope=project)`；
- `image.mutate` ↔ `canvas.*`（像素/格式 vs 图层/文字）；
- 导入四件套：`import_settings` 改选项、`import_status` 轮询、`import_queue` 全局扫；
- 回滚判定顺序：未 keep → `changes.revert`；已提交 → `git.restore`；编辑器误操作 → `editor.undo`；
- `editor.run_state`（编辑器自身运行态）↔ `runtime.run`（可驱动的一局）；
- `workspace.write` → 单点改动用 `apply_patch`，多文件用 `batch`。

## 四、岗位面：23 → 25

新增两个岗位（`core/team_policy.cpp` 的 `add_job`）：

- `tools`（工具与管线工程师）：插件、导入/构建管线、资产校验、团队自动化；验收要可运行命令和日志。
- `security`（安全与合规）：密钥、权限、沙箱边界、许可与来源、什么可以离开本机；验收要证据和影响面。

同时新增两个 bundle：`verify`（`image.compare,scene.validate`）给 orchestrator/qa/godot/tech-art/tools/security；`memory`（`memory.append`）给 orchestrator/designer/godot/tools/security。

岗位技能：`skills/role-tools/SKILL.md`、`skills/role-security/SKILL.md`，与既有 23 篇同构（交付物 / 开工先读 / 工具面对应 / 自检 / 交接 / 红线 / 验收别人交过来的东西）。`_builtin_role_standard` 补了两段标准文本。

随包技能重新生成：49 文件 / 394110 字节 / 26 包（godot-docs + 25 个 role-*）。

## 五、踩坑记录（重要）

**不要往 `team_policy.cpp` 里写中文字面量。** 这个文件的岗位标签与描述一律写英文，中文靠 `editor/translations/editor/zh_Hans.po` 翻译。直接写中文会在运行时变成 `å·¥å...`（源文件里字节是对的，但这条编译路径拿到的不是 UTF-8）。本轮已在 `.po` 补了 4 条（两个标签 + 两段职责），与 `Server Developer` 等条目相邻。

## 六、验收

| 项 | 结果 |
| --- | --- |
| `python tools/check.py` | OK（7 步：layout / tool contracts / team scopes / playbooks / bundled skills / role skills / python syntax） |
| 工具面 | 173 工具 / 15 能力位 / 52 族 / 26 常驻 |
| 岗位面 | 25 岗 / 64 bundle（58 共享 + 6 独占） |
| `g414_scene_validate` | 18 / 0 |
| `g415_compare_memory` | 32 / 0 |
| `g416_scans` | 35 / 0 |
| `g161_game_team` | 269 检查全过（含新岗位的标签、职责、工具白名单、成员数） |
| `g155_engine_team` | exit 0 |

### 已知遗留（不是本轮引入）

- `tests/c6_game.py`：基线时代（12-10）写死的 23/42/53 与当前工具面（39/…）不符，且在 game 模式跑 `scene.query` 会崩（baseline 二进制同样崩）。已用 `git stash` 回退验证过：**修复前就失败**，与本次改动无关。
- `tests/g168_tool_gaps.py`：`art_shared_count == 10`、`bundle_count == 24` 是旧政策形状的字面量（当前 shared 已是 30）。art 岗位的 shared/bundle 本轮未动，因此同样是既有漂移。

两者都需要单独一轮把字面量换成结构化断言，本轮不动。