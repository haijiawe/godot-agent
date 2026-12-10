# G66 运行时操控层：游戏对象、命令发现与原生输入

> 状态：**已完成并真机验收**。v2 现在能在编辑器里启动真实游戏进程，借入游戏场景节点/资源，读写实时属性、调用脚本方法，发现游戏注册命令，并向游戏注入键盘、鼠标按键、移动和滚轮事件。工具面从 62 增至 **63 个产品工具 / 12 个能力位**。直接端点 `tests/g66_runtime_objects.py` **60 项 0 失败**；真实工具层 `tests/g66_tool_layer.py` **19 项 0 失败**，包含动态确认门与 `runtime.run` 启动/停止闭环。

## 1. 为什么做 G66

G65 的统一对象层只覆盖**编辑器进程**：编辑场景节点、`res://` 资源、editor-only 单例。但“像真人一样操作 Godot”还缺游戏进程里的手脚：

- 看得到游戏运行时场景树，才能知道角色、敌人、UI 现在是什么样；
- 能借入实时 Node/Resource，才能读 `hp`、位置、动画状态，调用角色脚本；
- 能发现游戏注册命令，才能不靠猜参数调用 `get_state` / `set_score`；
- 能发真实键鼠事件，才能让角色真的走、跳、点按钮，而不是只改属性。

G66 把这三段接上：`runtime.object`、`runtime.command` 的 `list/describe`、`runtime.input` 的原生键鼠。

## 2. `runtime.object`：游戏进程对象层

`runtime.object` 是 T3、`editor_only=true`、`dry_run=true` 的工具，通过 `runtime.run` 启动的游戏端点执行。内部 `GameObjectService` 持有一个会话固定为 `"game"` 的 `EngineObjectStore`。

| action | 行为 |
|---|---|
| `tree` | 从 `/root` 或指定节点 BFS，回 `path/name/class/depth/children/scene_file_path/script`；`depth` 0..16，`limit` 1..2000；节点不存在回 `not_found` |
| `attach` | `kind=auto/node/resource`；node 解析 `SceneTree::get_root()` 下路径，支持 `/root` 与相对路径；resource 只收 `res://`、必须存在，用 `CACHE_MODE_REUSE` 加载；重复 attach 复用句柄 |
| `inspect` | 回 `class/inherits/instance_id/is_node/is_resource/is_refcounted/script`、`properties[]`、`methods[]`、`signals[]`、`counts/truncated/missing`；`names` 最多 256，`limit` 1..256 |
| `get` | 按 `names` 或全部属性读取，`handle_objects=true` 默认把返回 Object 递归接入句柄，单次最多 64 个 |
| `set` | 整批校验，按 `PropertyInfo` 类型做 `resource_value::coerce`；OBJECT 值用 `{"object": handle}` 或 `{"handle": handle}`；`dry_run` 回 old/new 不写；真实写回 `raw=true`、`undo_recorded=false` |
| `call` | 校验方法存在、阻塞方法、arity、参数类型；`dry_run` 回 `arg_types`；真实调用 `Object::callp`，结果中的 Object 自动句柄化；脚本无实例时回 `script_instance=false` |
| `release` | 释放租约，`object_preserved=true`；不删除游戏节点/资源 |
| `list` | 回当前句柄快照、`attached/origin/label` |

句柄：`EngineObjectStore` 单会话上限 256；自动句柄单次 64；`release` 后访问回 `stale_handle`；游戏进程退出/`runtime.release_all` 清空。resource 在 attach 期间由工具内 `Ref<Resource>` 保活到 `store.attach` 完成，避免“Ref 离开作用域后指针悬空”的 G66 实测问题。

## 3. `runtime.command`：命令发现

`runtime.command` 从“只调用”扩展为：

| action | 行为 |
|---|---|
| `call` | 默认值，沿用 `command` + `args` 调用游戏 `AgentHost.register_command` |
| `list` | 列出当前游戏注册命令的 `name/schema`，不传 `command` 即全部 |
| `describe` | 必须给 `command`，只回这一条；找不到回 `not_found` + `available` |

模型先 `list/describe` 拿到参数表，再 `call`，避免盲猜 `args`。工具层测试覆盖 `get_state` 的发现与 schema 回读。

## 4. `runtime.input`：原生键鼠

`runtime.input` 保留 `action`，新增 `kind`：

| kind | 主要参数 | 行为 |
|---|---|---|
| `action` | `action`、`pressed`、`strength_percent` | 原有 `InputMap` 动作按下/释放 |
| `key` | `keycode`、`pressed` | `find_keycode` 解析，构造 `InputEventKey`，设 `keycode/physical_keycode/key_label`，`Input::parse_input_event` |
| `mouse_button` | `button=left/right/middle/wheel_up/wheel_down`、`pressed`、`position`、`factor` | 构造 `InputEventMouseButton`；`position` 是 0..1 归一化坐标，按游戏根视口尺寸换算；维护 `button_mask` |
| `mouse_motion` | `position`、`relative` | 构造 `InputEventMouseMotion`；未给 `relative` 时按上次位置计算，坐标同样归一化 |
| `mouse_wheel` | `pressed=true/false`、`factor`、`position` | `pressed=true` 发 `WHEEL_UP`，`false` 发 `WHEEL_DOWN`，`factor` 回读 |
| `text` | 不支持 | 用 `key` 或游戏命令输入文本 |

返回 data 带 `kind`、`frame`、`position`、`viewport_width/viewport_height`；非法 `keycode`、`button`、`position` 回 `invalid_params`。`runtime.release_all`/退出会释放按下的动作与鼠标按键。

## 5. 确认门与边界

- `runtime.object set` 与 **非只读** `call` 在未确认时回 `confirmation_required`，带 `raw=true`、`undo_recorded=false`、`confirm_request`；确认后仍不进 `UndoRedo`、不改 `scene_version`。
- 只读方法判定是前缀启发式：`get_/is_/has_/can_/find_/to_/validate_` 加少量白名单；自定义 getter 可能多一次确认。
- `runtime.object` 是 T3：只在危险档可见；`runtime.run` 与游戏端点是前置。
- 不覆盖：OS 级全局输入、进程内存、窗口外点击、游戏未启动时的对象访问。
- 游戏脚本方法可直接调，不受编辑器 `@tool` 限制；这是游戏进程，脚本实例存在。
- `runtime.input` 只发 Godot `Input` 事件，不保证游戏一定消费；判据要回读游戏状态。

## 6. 验收

| 测试 | 结果 | 覆盖 |
|---|---|---|
| `tests/g66_runtime_objects.py` | **60 / 0** | 直接游戏端点：tree/attach/inspect/get/set/call/release/list、命令 list/describe/not_found、资源 Animation、句柄 stale、键/鼠标按键/移动/滚轮/action、非法输入 |
| `tests/g66_tool_layer.py` | **19 / 0** | 真实编辑器外部桥：`runtime.run start` → 等 ready → `runtime.object tree/attach/get/set/call` → `runtime.command list/describe` → `runtime.input key/mouse` → stop；含未确认拒绝与确认后写/调用 |
| G4 回归 | **24 / 0** | `runtime.input/time/step/command` 旧路径 |
| G65 回归 | **69 / 0** | 编辑器统一对象层不回退 |
| G23 回归 | **57 / 0** | `engine.object` 游离对象不回退 |
| G1 / G2 / G3 / C6 | **83 / 103 / 187 / 3 档** | 会话/契约/场景/C6 三档工具面 |

日志：`%TEMP%\g66-test-6.out`、`%TEMP%\g66-tool-5.out`、`%TEMP%\g66-g4-1.out`、`%TEMP%\g66-g65-1.out`、`%TEMP%\g66-g23-1.out`、`%TEMP%\g66-g1-2.out`、`%TEMP%\g66-g2-1.out`、`%TEMP%\g66-g3-2.out`、`%TEMP%\g66-c6-3.out`；构建 `%TEMP%\g66-build-6.log`。

## 7. 代码位置

- `engine/modules/agent/runtime/game_object_service.{h,cpp}`：游戏对象层。
- `engine/modules/agent/runtime/runtime_server.{h,cpp}`：`GameEndpoint` 的 `runtime.object` / `runtime.commands` / `runtime.input`。
- `engine/modules/agent/runtime/runtime_manager.{h,cpp}`：工具层参数白名单、动态确认门、`runtime.command` list/describe。
- `engine/modules/agent/runtime/runtime_tool.{h,cpp}`：`tool_runtime_object`。
- `engine/modules/agent/agent_host.{h,cpp}`：`describe_game_commands`。
- `specs/tools/runtime.toml`：`runtime.object`、`runtime.command action`、`runtime.input kind/keycode/button/position/relative/factor`。
- `tests/fixtures/g4-project/*`：`hp`、Player、`_input`、`get_player/take_damage`、`probe.tres`。
- `tests/g66_runtime_objects.py`、`tests/g66_tool_layer.py`。
