# 99 · G94：从零建场景与等待节点信号

> 状态：已实现并真机验收。工具面 116→117（`scene.create`）；`runtime.wait` 增加 `mode=signal`，不新增产品工具。T2 51→52、T3 27、能力位仍 12。
> 测试：`tests/g94_scene_create_wait.py` headless **43/0**。

## 1. 为什么补这两个口

G93 之后剩下的不是大块空白，而是两个会挡住真实工作流的窄口：

- 只有 `scene.open`，没有“从零创建一个场景”的入口。用户要让 agent 新建关卡/测试场景，只能先手写 `.tscn` 或走 `scene.mutate` 的另一条路径。
- `runtime.wait` 已有 frames/milliseconds/command/property，但游戏脚本里最自然的完成信号是节点 signal；只能轮询属性会把确定性等待写成忙等。

因此 G94 只补这两个语义入口，不恢复 v1 的低层工具清单。

## 2. `scene.create`

契约在 `specs/tools/scene.toml`，实现 `engine/modules/agent/scene/scene_create.{h,cpp}`。

| 参数 | 类型 | 默认 | 语义 |
|---|---|---|---|
| `path` | string | 必填 | `res://` 下的 `.tscn`/`.scn`；拒绝 `..`、反斜杠与非场景扩展 |
| `root_type` | string | `Node3D` | `ClassDB` 中存在、继承 `Node`、可实例化的类 |
| `root_name` | string | 空 | 空时取文件名 basename；显式名字被 `validate_node_name()` 改写则拒绝，不静默改名 |
| `open` | bool | true | 创建后是否打开；打开成功返回 `opened=true, status=ready` |
| `overwrite` | bool | false | 已有文件时必须显式覆盖 |

行为要点：

- 目标父目录必须已存在，不自动建目录；不存在返回 `precondition_failed`。
- 目标已在编辑器打开、是当前编辑场景或有未保存改动时返回 `conflict`（`reason=scene_is_open`），避免覆盖正在编辑的场景。
- 已有文件且 `overwrite=false` 返回 `precondition_failed`；`overwrite=true` 在非 dry-run 且未确认时返回 `confirmation_required`，确认后才替换。
- 先 `ClassDB::instantiate` 建根、`set_name`、`PackedScene::pack`，再 `ResourceSaver::save`；写失败恢复旧字节，新文件失败删除半成品。
- 成功后 `EditorFileSystem::update_file`、`invalidate_scene_cache`，按 `open` 调 `EditorInterface::open_scene_from_path`。
- 返回 `applied/created/overwritten/exists/bytes/sha256/status/root/root_name/root_type/opened`。

实现中发现并修掉一个默认值陷阱：契约会把 `root_name` 的空默认值放进 `args`，不能拿 `args.has("root_name")` 判断“用户显式传名”；改为先保存 `requested_root_name`，只有非空且被清洗过才拒绝。

## 3. `runtime.wait mode=signal`

契约在 `specs/tools/runtime.toml`：`mode` 增加 `signal`，新增 `signal` 参数。`runtime.wait` 仍是 T3 / `runtime.control` / editor-only。

游戏端新增内部端点方法 `runtime.signal`（不是产品工具）：

- `watch`：解析 `path` + `signal`，`Node::has_signal` 校验，创建 `SignalWatch`，用 `Object::CONNECT_ONE_SHOT` 连接自定义 `CallableCustom`；返回 `watching/node/signal`。
- `poll`：返回 `watching/fired/count/node/signal/node_alive`；触发后带 `args`。
- `unwatch`：断开并释放 watch。

`GameEndpoint` 不是 `Object`，不能直接 `Callable(this, ...)`，因此用 `SignalWatchCallable : CallableCustom` 持有 `SignalWatch*`，`get_object()` 返回空 `ObjectID`，`is_valid()` 以 watch 指针判断；这是本轮最不直观、也最需要真机验证的实现点。

`RuntimeManager::wait` 进入循环前发 `watch`，每轮 `poll`，`fired=true` 即返回 `matched=true` 与 `args`；进程退出、超时、watch 失败都会 `unwatch`，超时返回 `code=timeout` 且 `data.timed_out=true`。超时后再等同一信号可重新 watch，测试已覆盖。

## 4. 真机验收

`tests/g94_scene_create_wait.py` 复用 `tests/fixtures/g68-project`：

- `scene.create`：dry-run 不写文件、创建并打开、根类型/路径回读、`open=false` 不切换当前场景、已有文件无覆盖拒绝、开放场景冲突、覆盖确认门、确认后覆盖、未知/抽象 root_type、`root_name` 清洗拒绝、非场景扩展名、越界路径、父目录不存在。
- `scene.create` 二进制分支：创建 `.scn` 并打开、回读 `Node3D` 根；对未打开的已有 `.tscn` 做 dry-run 覆盖预览，确认返回 `exists/overwrite` 且文件字节未变。
- `runtime.wait signal`：游戏启动后 `pulse_later` 延迟 10 帧发 `agent_pulse(7)`，等待成功并回读参数；无信号超时；超时后再次等待成功；未知 signal/未知节点/缺 signal 参数分别拒绝。
- 43 项全过。

运行：

```powershell
python tests\g94_scene_create_wait.py --headless
```

夹具 `g68_game.gd` 新增 `signal agent_pulse(value: int)`、`pulse_later` 命令与 10 帧倒计时发射；不影响原有 G68 的 command/property 等待。

## 5. 构建与计数

- 编辑器构建：`%TEMP%\g94-build-3.log` EXIT=0（首次失败是 `CONNECT_ONE_SHOT` 未加 `Object::` 前缀，已修）。
- `tools/check.py`：117 tools / 12 capabilities / 105 Python files。
- G3 夹具编辑器可见数：写档 87→88、危险档 87→88；只读仍 38。`scene.create` 是 T2 `scene.write`，写档可见；`scene.signal` 仍是 T3，不出现在写档。

## 6. 边界

- `open=true` 后立即 `scene.query` 可能仍看到上一个编辑场景：编辑器打开场景是队列式的，`scene.create` 返回 `ready` 表示 `get_edited_scene_root()` 已指向新根，但同一帧的查询缓存/编辑器切换可能还没落定。测试用轮询 `scene.query` 等待；调用方要立即读新场景也应轮询，不要只调用一次。
- 不做自动建目录、不做场景模板、不做根节点以外的初始子树；这些交给后续 `scene.mutate`。
