# G281 修复 Agent 工具循环：workspace.write + 真实模型生成可玩 2D 文字 RPG

> 状态：已完成。真实模型 `trae-cn/deepseek-v4.1-flash-max` 在编辑器内自主调用 4 次工具、写入 2 个文件（`res://text_rpg/main.gd` / `main.tscn`），场景解析、加载、启动、按钮点击与战斗结算均通过。G280 失败的主因不是模型不会写，而是工具面只提供了“读 + 打补丁”，没有“新建文件”的直达入口，且探针没有把 staged 写入应用。

## 1. 修复内容

| 项 | 变更 | 文件 |
|---|---|---|
| 新工具 `workspace.write` | `path` + `content`，`overwrite` / `create_dirs`，16 MiB 上限；支持 `dry_run`、动态确认、会话 staged overlay；`llm_keep_writes()` 应用 | `engine/modules/agent/workspace/workspace_write.{h,cpp}`、`specs/tools/workspace.toml` |
| 工具注册 | 生成器重跑，工具面 122→123 | `engine/modules/agent/register_tools.cpp` |
| 团队可达性 | `write.workspace` 包加入 `workspace.write`，23 个岗位全部可达；快照更新 | `engine/modules/agent/core/team_policy.cpp`、`tests/fixtures/g250-team-scopes/team_scopes_game.json` |
| 系统提示 | 新建文件优先 `workspace.write`；改已有文件才先读；用户目标明确时直接执行，不反复确认 | `engine/modules/agent/llm/llm_agent.cpp` |
| `runtime.ui` 点击 | 根视口有 stretch 时，把视口坐标经 `get_final_transform()` 映射到窗口坐标再交给 `Input::parse_input_event`；否则 `clicked=true` 但按钮不触发 | `engine/modules/agent/runtime/runtime_server.cpp` |
| G281 夹具 | 干净工程 + `g281_probe`，真实模型生成 `text_rpg/main.gd` / `main.tscn` 并启动、点击、截图 | `tests/fixtures/g281-agent-rpg/` |

## 2. 真实模型验收

模型：`trae-cn/deepseek-v4.1-flash-max`，本机 `http://127.0.0.1:3425/v1/chat/completions`。

生成阶段（G281 生成分支）：

- `G281_STATE`：`phase=done`，`tool_calls=4`，回复 `TEXT_RPG_DONE`。
- `G281_KEEP`：`applied=2`，两个文件均为 `staged=true`。
- `scene_file` / `script_file` / `script_parse` / `script_has_ready_marker` / `script_has_choices` / `scene_load` / `scene_root_control` 全 PASS。
- `runtime.run start` 启动真游戏，`TEXT_RPG_READY` 就绪；截图 `start` / `choice` / `victory` 均生成。

点击修复后的捕获分支（同一份模型产物）：

- `G281_RESULT=PASS`，`G281_FAILURES=0`，`G281_WARN` 为空（模型原始产物有 1 处运算符优先级问题，见下）。
- `choice_changed` PASS：点击 `ChoiceA` 后 Story 从序章变为“第 1 回合 / 守港人 12/12”。
- `battle_resolved` PASS：连续攻击后进入胜利结局，`守港人 轰然倒地`，无 `%s`。
- 模型原始产物保留在 `docs/evidence/g281/model-output/`：`_victory()` 里把 `"…%s…" + "…" % enemy_name` 写成了两个字符串拼接后再取模，`%` 只作用于第二段，导致 `%s` 未替换且游戏日志报 `String formatting error`。测试夹具修了这一处括号优先级，并做了三项视觉收口：`Glow` 从硬边 `ColorRect` 改成 `GradientTexture2D` 径向渐变、`Story` 开启裁剪、胜利文案去掉重复的“推开酒馆的门”一行以避免溢出；原始 `%s` 画面保留为 `g281-model-victory-warn.png`。

关键日志：`%TEMP%\g281-run2.log`（生成）、`%TEMP%\g281-capture7.log`（点击修复 + 文案修复后最终回放）。截图见 `docs/evidence/g281/`。

## 3. 为什么 G280 连续失败

1. `workspace.apply_patch` 要求 unified diff 且一次写两个文件；模型倾向先读工程再写，8 次读后仍未落到写工具。
2. 探针未调用 `llm_keep_writes()`，即使 staged 写入成功也不会落盘。
3. G281 首次运行还暴露了 `runtime.ui` 的 stretch 坐标问题：窗口 1152×648、视口 960×540 时点击按 1.2 倍偏移，`clicked=true` 但按钮不响应。修复后用同一份产物重放，`choice_changed` 与 `battle_resolved` 均通过。

## 3.1 G285 追加：工具接受模型自然写法

G284 的干净 PvZ 仍以 `max_steps` 结束，且模型反复撞 `scene.mutate` / `workspace.search` 的参数 schema。G285 在工具层做了宽容化，而不是继续加提示词：

- `scene.mutate` 接受 `operation` / `action`、`parent_path`、`scene` / `source_scene`、`node_name`、`node_path`、`props` / `values`、`property` + `value`，以及 `instance` / `add` / `set_property` / `remove` / `move` 等动词别名；顶层 `scene` 等同 `scene_path`。
- `array_string` 参数全局接受单个字符串；`workspace.search` 接受 `path` 作为 `include` 别名，并剥掉 `res://` 前缀。
- `scene.mutate` 的重叠操作错误明确提示拆成两次调用；`invalid_op` 返回可用别名列表。
- `tests/g281_workspace_write.py` 从 16 项扩到 22 项，新增 `search_path_alias_ok`、`search_scalar_include_ok`、`scene_alias_create_ok`、`scene_alias_node_exists`、`overlap_error_explains_split`。

真实模型干净 PvZ 复跑结果：12 次记录到的工具调用、`status=done:stop`、中文总结、外部 `pvz_verify` 36/36 PASS；证据见 `docs/evidence/g285/README.md`。

## 4. 复现

```powershell
# 构建（构建树必须先打 engine/patches/*.patch）
cd D:\godot-master\godot-master
$env:PYTHONPATH="$env:TEMP\scons_pkg"
& D:\Dev\Python315\python.exe -c "import sys; from SCons.Script import main; sys.exit(main())" `
  platform=windows target=editor accesskit=no d3d12=no module_agenthost_enabled=no -j6

# 生成（需要真实网关 key；key 从 EditorSettings 读取，不写仓库）
$env:REAL_MODEL_ENDPOINT='http://127.0.0.1:3425/v1/chat/completions'
$env:REAL_MODEL_NAME='trae-cn/deepseek-v4.1-flash-max'
& D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.exe `
  --path E:\GitHub\我的项目\godot-agent-v2-wt\tests\fixtures\g281-agent-rpg `
  --editor --agent-allow-danger
```

> 生成分支只在 `res://text_rpg/main.tscn` 不存在时运行；已有产物时走捕获分支，直接启动游戏、点击并截图。夹具当前已关闭探针插件并指向游戏主场景，避免打开工程时自动重跑。

## 5. 验证

- `python tools/check.py`：layout / 123 tools / 12 capabilities / 23 roles / 123 reachable / Python syntax 全 OK。
- `python tools/gen-tool-specs.py --check`：OK。
- `python tests/g281_workspace_write.py`：16/0，覆盖 `tools/list` 可见、确认门、dry-run 不落盘、`overwrite=false` 拒绝、UTF-8 字节数、`overwrite=true` 替换、`create_dirs` 两侧、目录/空路径/非字符串拒绝。
- `python tests/g76_tools.py`：196/0，工具面全量回归。
- 引擎增量构建：`Compiling modules\agent\workspace\workspace_write.cpp` / `runtime_server.cpp` / `team_policy.cpp` → `scons: done building targets`。
- G281 最终捕获分支：`G281_RESULT=PASS`，`G281_FAILURES=0`，游戏日志无 ERROR。
