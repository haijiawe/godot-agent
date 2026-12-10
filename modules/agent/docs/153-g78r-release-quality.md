# G78R 发布质量：真实工程 20 任务、故障注入、性能与安装包

> 状态：**已完成**。`RELEASE_GATE=PASS`，20/20 任务 PASS，4/4 故障恢复断言 PASS，3 项性能 p95 均在 20 ms 内，安装包 19/19 检查 PASS。
> 本文不覆盖旧的 [84-g78-engine-coverage.md](84-g78-engine-coverage.md)（引擎窄口补齐）；G78R 是发布质量门。

## 1. 为什么叫 G78R

路线图 [76-agent-product-roadmap.md](76-agent-product-roadmap.md) 第 191 行的 G78 是“发布质量：真实项目 20 任务、故障注入、性能预算、安装包”。仓库里已有 `docs/84-g78-engine-coverage.md`，为免重名，本里程碑记作 **G78R**，成果独立成文。

## 2. 真实工程夹具

`tests/fixtures/g78r-project` 不是空壳，包含：

| 资产 | 内容 |
|---|---|
| `project.godot` | 应用名 `Northstar Studio`、主场景 `res://main.tscn`、autoload `GameState`、启用 `g78r_probe` 插件 |
| `main.tscn` | `Main`（Node3D）→ `World/Ground`、`Player`（CharacterBody3D）、`Player/AnimationPlayer`、`Camera3D`、`HUD/Panel/Title` |
| `scripts/player.gd` | `class_name NorthstarPlayer`、`@export speed`、`damaged` 信号、`take_damage` |
| `scripts/game_state.gd` | autoload、`score/wave/add_score` |
| `materials/ground.tres` | StandardMaterial3D，albedo `Color(0.18,0.35,0.22,1)` |
| `ui/theme.tres` | Button/Label 颜色与字号 |
| `locale/en.tres` | Translation，`hello/release_ready` 两条消息 |
| `animations/player_idle.tres` | 1 秒 Animation，`Body:position` 值轨道 |
| `export_presets.cfg` | Windows Desktop 预设，`build/northstar.exe` |
| `notes.txt` | 唯一 needle `G78R_NEEDLE_731` |
| `.agent/design.md` | 项目记忆 |
| `addons/g78r_probe/plugin.gd` | 真机探针：配置 LLM、打开场景、跑 20 任务、自动批准、验证副作用与故障恢复 |

## 3. 20 个任务

驱动 `tests/g78r_release.py` 用确定性 OpenAI-compatible SSE mock；mock 按 prompt 里的 `[G78R:<tag>]` 选择任务，探针用真实场景/文件/工具状态断言，不相信模型自述。

| # | 任务 | 覆盖 |
|---|---|---|
| 1 | `read_project` | `workspace.read` 工程入口 |
| 2 | `search_needle` | `workspace.search` 唯一 needle |
| 3 | `symbols` | `workspace.symbols` GDScript 符号 |
| 4 | `scene_query` | `scene.tree` / `scene.node.get` |
| 5 | `diagnostics` | `workspace.diagnostics` |
| 6 | `create_node` | `scene.mutate create` |
| 7 | `set_position` | `scene.mutate set` 向量属性 |
| 8 | `rename_node` | `scene.mutate set` 改 `name`（无 `rename` op） |
| 9 | `duplicate_player` | `scene.mutate duplicate` |
| 10 | `reparent_clone` | `scene.mutate reparent` |
| 11 | `remove_clone` | `scene.mutate delete` |
| 12 | `query_material` | `material.query` 材质 albedo |
| 13 | `query_theme` | `theme.query` 主题字号 |
| 14 | `query_locale` | `localization.query` 翻译消息 |
| 15 | `project_query` | `project.query` 应用名/主场景 |
| 16 | `project_input` | `project.input` 注入 Space 并回读事件 |
| 17 | `animation_query` | `animation.query` 轨道/关键帧 |
| 18 | `plan` | `task.plan` → `task.status` 计划 |
| 19 | `scene_create` | `scene.create` 新场景文件 |
| 20 | `scene_save` | `scene.save` 确认门 + 落盘 |

写任务走真实 `scene.mutate` / `scene.save`；`scene.save` 需要人工批准，探针检测 `waiting_approval` 后调用 `host.llm_approve(true, ...)`。`scene.mutate` 的 create/set/duplicate/reparent/delete 在本档位下不逐次确认；确认门本身由 `scene.save` 覆盖。

## 4. 故障注入

| 故障 | 断言 |
|---|---|
| `fault_503` | 一次 503 后自动重试并成功，`fault_retry_count >= 1` |
| `fault_unknown_tool` | 模型调用不存在工具后能恢复，下一轮正常 |
| `fault_malformed` | 一次畸形 SSE 后进入终态，不粘死；随后 `fault_after_malformed` 正常任务 PASS |
| `fault_fallback` | primary endpoint 失败后 fallback model 成功，`fault_fallback_used=true` |

## 5. 首轮失败与修复

首轮 12 项失败，全部是驱动/夹具问题，不是引擎回归：

1. `scene.mutate` 没有 `rename/move/remove`；改用合法 `set`（改 `name`）/`reparent`/`delete`。
2. 探针 `_tool_data()` 读 `reply["result"]`，实际信封是 `{"ok","code","data"}`；改读 `data`，`project.input` 与 `task.status` 断言恢复。
3. `side_approvals` 原要求 `>=8`，但只有 `scene.save` 进确认门；改为 `>=1`，并保留对具体批准记录的检查。
4. `scene_save` 在确认门重试下产生 2 条 tool call 记录、1 次实际保存；探针期望改为 2。
5. `locale/en.tres` 在启动时被 `[internationalization]` 注册，但引擎没有对应 loader；从 `project.godot` 移除该注册，`localization.query` 仍可查询文件内容。

修复后第二轮 20/20 + 1 个恢复任务 PASS，`G78R_FAILURES=0`。

## 6. 性能预算

`benchmarks/g78r_release_perf.py` 用 `V2Engine` 走真实本机 NDJSON 路径，预热 5 次后采样：

| 调用 | 次数 | p50 | p95 | max | 预算 |
|---|---:|---:|---:|---:|---:|
| `tools/list` | 60 | 2.06 ms | 3.13 ms | 3.78 ms | 20 ms |
| `workspace.read` | 40 | 7.09 ms | 8.43 ms | 18.52 ms | 20 ms |
| `agent/snapshot` | 30 | 2.00 ms | 3.10 ms | 3.92 ms | 20 ms |

`workspace.read` 的 p95 8.43 ms 在预算内；本轮 max 18.52 ms 也未超过 20 ms。工具面 117 个，`external/stats` 记录 147 次请求、dispatch 30,026 µs、serialize 1,834 µs。

## 6.1 400 节点大场景回归

`tests/g78r_release.py --bigscene --nodes 400` 在复制夹具后往 `main.tscn` 注入 `Main/Big/N000..N399`，再跑同样的 20 个任务与故障注入；`scene.open` 后探针直接核对 `Big.get_child_count()==400`，`scene.save` 后回读文件必须仍含 `N000` 与 `N399`。

| 项 | 结果 |
|---|---|
| 任务 | **20/20 PASS** |
| 故障恢复 | 1 个恢复任务 PASS；`retry_count>=1`、fallback 使用成立 |
| 审批 | 1 次 `scene.save` 人工批准 |
| 结果 | `G78R_FAILURES=0`、`G78R_RESULT=PASS` |
| 证据 | [evidence/g235/g78r-bigscene.txt](evidence/g235/g78r-bigscene.txt) |

注入只发生在临时副本，不污染夹具；400 个节点低于 `scene.query` 的 2000 节点上限。

## 7. 安装包

`tools/installer.py` 产出一个单根 `godot-agent-v2/` 的 portable zip：

- 引擎窗口/控制台二进制；
- `engine/modules/agent` 源码、`specs/`、`tools/`；
- G78R 夹具与 `tests/g78r_release.py`、性能脚本；
- `install.ps1` / `uninstall.ps1` / `manifest.json` / `README-PACKAGE.md`。

`install.ps1` 默认复制到 `%LOCALAPPDATA%\GodotAgentV2` 并创建桌面快捷方式；`-DryRun` 只打印目标；`uninstall.ps1` 删除快捷方式与目录。`--check` 做 19 项：zip 可读、单根、manifest 字段、引擎/安装器/卸载器/测试/夹具存在、无绝对路径/缓存、体积、引擎 `--version`、dry-run 不落盘、真实复制、安装后引擎可运行、卸载目录消失。

第一版 `console.exe` 在长临时路径下报 “Main executable ... not found”；原因是控制台包装器对长路径的解析，改用短路径 `%USERPROFILE%\.g78r-check` 后通过，并让安装目标保持在短路径。安装包不包含导出模板，`export.run` 在缺失模板时仍返回 `export_unavailable`。

## 8. 发布门

`tools/release_gate.py` 顺序跑：

1. `tools/check.py`（123 工具契约 + 173 个 Python 文件语法）
2. Rust `cargo test --workspace --offline`（本 worktree 没有 `control-plane/`，自动跳过）
3. `tests/g78r_release.py`（20 任务 + 4 故障）
4. `benchmarks/g78r_release_perf.py`
5. `tools/installer.py --check --out dist/godot-agent-v2-setup.zip`

任一非绿即失败；报告写到 `docs/evidence/g78r/release-gate.json`。

## 9. 证据

| 文件 | 内容 |
|---|---|
| `docs/evidence/g78r/release-gate.json` | 5 步 gate 的退出码、耗时、输出尾部、安装包路径/体积 |
| `docs/evidence/g78r/acceptance.txt` | 第二轮真机日志（20 任务 + 故障注入） |
| `docs/evidence/g78r/perf.json` | 性能原始采样汇总 |
| `docs/evidence/g78r/installer-check.txt` | 安装包 19 项检查输出 |
| `docs/evidence/g235/g78r-bigscene.txt` | 400 节点大场景下 20 任务 + 故障注入真机日志 |
| `dist/godot-agent-v2-setup.zip` | 发布安装包（约 91 MB） |

真机命令：

```powershell
D:\Dev\Python315\python.exe tools\release_gate.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe
```

## 10. 已知边界

- `Parameter "t" is null` 在探针退出阶段由 dummy renderer 打印，发生在 `G78R_RESULT=PASS` 之后，不影响结果；headless 无真实纹理，属已知渲染噪声。
- `Parse JSON failed` 是 `fault_malformed` 故意注入的畸形 SSE，属于测试预期。
- 2026-12-07 修正故障 mock：`fault_503` 与 `fault_fallback` 的首次响应必须是真实 HTTP 503，不能把错误 JSON 包在 HTTP 200 里；引擎的默认重试只认 408/429/5xx 与网络错误，HTTP 200 的错误体不会被当成 transient。
- `scene_save` 在确认门重试下计 2 条调用记录、1 次实际保存；断言以实际保存和批准记录为准。
- 安装包不含导出模板；导出真实游戏仍需匹配版本的模板。
- 本 worktree 是纯 C++ 引擎侧，无 `control-plane/`，发布门自动跳过 Rust 测试；主仓的 Rust 测试仍按各自 CI 跑。
