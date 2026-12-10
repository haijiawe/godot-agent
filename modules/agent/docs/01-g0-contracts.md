# 01 · G0 契约：五个工具与一条闭环

> 状态：**G0 契约已实现并验收；G1 的会话/确认门/新错误码扩展见 [05-g1-acceptance.md](05-g1-acceptance.md)**。
> G0 只验证“能生成、能改、能跑、能看”这一条纵向链路。
> 代码与本文冲突时，先改本文并说明理由，再改代码；不要用实现反过来定义契约。

## 1. 模块边界

```text
engine/modules/agent/
├── config.py / SCsub
├── register_types.{h,cpp}     SCENE 级注册 AgentHost 单例
├── core/                      会话、能力位、错误码、取消令牌
├── tools/                     ToolRegistry、ToolCall/ToolResult、5 个 G0 工具
├── scene/                     场景快照（只读；句柄在 G3 引入）
├── workspace/                 文件读取、统一 Diff、诊断
├── runtime/                   游戏进程启动、日志、截图
└── ui/                        AgentDock（原生 EditorDock）
```

约束：

- 模块随 Godot 4.8 源码编译，不引入 GDExtension；
- 所有场景/资源/编辑器访问在主线程；
- 工具分发与工具实现之间不经过 JSON、不经过 Variant 序列化；
- `TOOLS_ENABLED` 之外不 include `editor/`，template 构建必须能编成空模块。

## 2. Tool ABI

```cpp
struct ToolCall {
    StringName name;
    Dictionary args;
    String call_id;
    bool dry_run = true;
    bool confirmed = false;
    uint64_t deadline_ms = 0;
};

struct ToolResult {
    bool ok = false;
    Dictionary data;
    StringName code;           // "ok" / "conflict" / ...；稳定字符串，不用数字猜
    String message;
    uint64_t undo_seq = 0;     // 0 = 无撤销事务
    int64_t elapsed_ms = 0;
    Array warnings;
};
```

规则：

1. `dry_run` 默认 `true`，写工具必须支持；只读工具可忽略。
2. 写工具必须声明 capability；未授权时工具不出现在工具清单（G0 为内存 registry，G7 才映射到 `tools.list`）。
3. 不可撤销操作必须 `confirmed=true`，否则返回 `confirmation_required`。
4. 返回值只放模型需要的最少字段；长文本必须带 `truncated` / `next_cursor`。
5. 错误用稳定 code，不把 C++ 异常/断言文本直接回给模型。
6. `deadline_ms` 是**软截止**：工具在开始前、每个可分割步骤之间检查；已经开始的不可中断操作
   （例如脚本执行、文件原子替换）必须如实返回 `elapsed_ms`，不能谎报已取消。
7. 所有工具在主线程注册和分发；只有明确标记 `thread=worker` 的纯数据工作可以下沉，
   回主线程只投递完整 `ToolResult`，不投递裸 `Object*`。

公开工具参数中的 `confirm` 映射到内部 `ToolCall.confirmed`；不要在工具实现里再解析
`confirm`，也不要把信封字段塞进 `args`。

### 2.1 G0 错误码

| code | 含义 | 模型应该做什么 |
|---|---|---|
| `ok` | 成功 | 读 `data` |
| `invalid_params` | 参数类型/范围/组合不合法 | 按 `data.param` 修正后重试 |
| `path_denied` | 路径越界或沙箱拒绝 | 换成 `res://` 内合法路径 |
| `not_found` | 文件/场景/运行 ID 不存在，或句柄从未签发 | 先查存在性，不盲目重试 |
| `stale_handle` | 句柄曾签发但租约已失效（释放/删除/场景切换/会话结束） | 重新查询拿新句柄；不要重试旧句柄 |
| `too_large` | 超出读取/补丁上限 | 分段读或缩范围 |
| `decode_failed` | 不是合法 UTF-8 文本 | 当二进制处理，不猜编码 |
| `invalid_patch` | Diff 格式/上下文不合法 | 重生成 Diff，不逐行猜 |
| `conflict` | 磁盘内容与基线不一致 | 重读文件后重新生成 patch |
| `confirmation_required` | 不可撤销操作缺确认 | 先 `dry_run`，再带确认重试 |
| `unknown_token` | 确认 token 缺失/过期/已用/绑定不符 | 重新 `request_confirmation`，不要猜 token |
| `cancelled` | 会话已取消，调用未开始或已停止 | 不要重试；新建/恢复会话后继续 |
| `busy` | 同一会话已有写事务 | 等当前写结束，或改只读操作 |
| `not_visible` | 当前能力位看不到该工具 | 不要猜名字；请求授权或换任务 |
| `policy_denied` | 项目团队策略不允许当前角色调用该工具 | 切换角色，或修改 `.agent/team_policy.json` 后热重载；无效策略会拒绝全部工具 |
| `parse_failed` | 解析器自身失败，不是源码语法错误 | 报告证据；不要把空诊断当通过 |
| `write_failed` | 临时文件/原子替换/权限失败 | 检查磁盘/权限；重试前确认未写半截 |
| `precondition_failed` | 场景/项目/运行状态不满足 | 按 `data.fix` 修正前置状态 |
| `process_failed` | 游戏进程启动失败 | 看 `data.exit_code` / `logs_tail` |
| `timeout` | 运行超时或工具软截止 | 收尸后用更短任务重试；先读 `data.completed` |
| `unsupported` | 当前构建/headless 不支持 | 换真窗口或换路径 |
| `internal` | 未归类的实现错误 | 停止重试，报告证据 |

`code` 是稳定字符串；`message` 面向人，`data` 放可照抄的修复字段（`param`、`path`、`fix`）。
不得把“没有权限”和“没有这个工具”混成同一个 code。

### 2.2 G0 工具元数据

| 工具 | capability | requires | tier | undo | dry_run | confirmation | async | thread |
|---|---|---|---|---|---|---|---|---|
| `workspace.read` | `workspace.read` | — | T1 | false | false | false | false | main |
| `workspace.apply_patch` | `workspace.write` | `workspace.read` | T2 | false | true | true | false | main |
| `workspace.diagnostics` | `workspace.read` | — | T1 | false | false | false | false | main |
| `scene.query` | `scene.read` | — | T1 | false | false | false | false | main |
| `runtime.run` | `runtime.control` | `runtime.read` | T3 | false | false | false | true | main |

`runtime.run` 是 T3：它会执行用户项目代码，默认档和写档都不可见，必须显式授予
`runtime.control`（G0 手工测试用 `--agent-allow-danger`）。它不修改场景，所以 `undo=false`，
但它必须受超时和进程收尸约束。

## 3. 五个工具

### 3.1 `workspace.read`

参数：

| 参数 | 类型 | 必填 | 说明 |
|---|---|---|---|
| `path` | string | 是 | `res://` 或项目根相对路径；拒绝 `..` 越界 |
| `offset` | int | 否 | 字符偏移，默认 0 |
| `limit` | int | 否 | 最多返回字符数，默认 12000，上限 64000 |

返回：`path`、`text`、`encoding`（`utf-8` / `utf-8-bom`）、`bytes`、`truncated`、
`next_offset`。

规则：

- `res://` 映射到项目根；裸相对路径也按项目根解析；
- 拒绝绝对路径、盘符、`file://`、包含 `..` 的规范化后越界路径、符号链接逃逸；
- `bytes` 是磁盘字节数，不是字符数；读取上限 4 MiB，超过返回 `too_large`；
- 二进制（NUL 字节或无效 UTF-8）返回 `decode_failed`，不猜测编码；
- `offset` 从字符边界开始，落在多字节字符中间时向前对齐到合法边界。

错误：`path_denied`、`not_found`、`too_large`、`decode_failed`。

### 3.2 `workspace.apply_patch`

参数：

| 参数 | 类型 | 必填 | 说明 |
|---|---|---|---|
| `patch` | string | 是 | 统一 Diff；支持多文件、新增/删除/修改 |
| `dry_run` | bool | 否 | 兼容参数；权威值是 `call_tool_ex.options.dry_run`，默认 true |
| `base_hashes` | object | 否 | path → sha256；用于调用方锁定的旧内容 |

确认不写在工具 `args` 里：G1 起走 `call_tool_ex.options.confirm_token`，由
`request_confirmation` 签发；legacy `call_tool(..., confirm=true)` 是旁路，不是产品路径。

返回：`files[]`（path、action、added、removed、hunks）、`conflicts[]`、
`preview`（前 200 行）、`applied`、`already_applied`、`checkpoint_id`（G2 起）。

Diff 格式：

- 标准 unified diff：`--- a/<path>`、`+++ b/<path>`、`@@ -old,count +new,count @@`；
- 新文件用 `--- /dev/null`，删除文件用 `+++ /dev/null`；
- 一个 patch 可包含多个文件；G0 只接受 UTF-8 文本，二进制显式拒绝；
- `path` 先去掉 `a/` / `b/` 前缀，再按 `workspace.read` 的沙箱规则解析；不支持 `..` 逃逸。

冲突与原子性：

- 应用前重新读文件并计算 `sha256`；与 `base_hashes` 不一致 → `conflict`；
- 未给 `base_hashes` 时，仍以“读到内容”作为本次基线；patch 应用前若 sha256 变化 → `conflict`；
- 先在所有目标目录写临时文件并 `FileAccess::flush()`（Godot 4.8 无通用 `fsync()`，G0 不做 fsync），全部准备成功后才逐个原子替换；
- 任一文件替换失败：用备份恢复已替换文件，整批返回失败；不得留下“改了一半”；
- 删除文件前先备份到项目内 `.godot/agent/backup/<txn>/`，G0 不做永久删除；
  该目录是事务内部路径，不经过 `workspace` 沙箱，也不暴露给工具参数；
- 同一 patch 第二次应用时：若目标内容已经等于 patch 后的内容，返回
  `ok=true, applied=false, already_applied=true`，不写盘、不报错；若既不是旧内容也不是新内容，
  返回 `conflict`。

错误：`path_denied`、`not_found`、`conflict`、`invalid_patch`、`too_large`、`write_failed`。

G0 的 `apply_patch` 只处理 UTF-8 文本；二进制/编码不支持时明确报错。

### 3.3 `workspace.diagnostics`

参数：`paths`（string[]，可空；空表示当前编辑场景相关脚本，若没有编辑场景则返回空数组并带
`reason="no_active_scene"`）。

返回：`diagnostics[]`，每项 `path`、`line`（1-based）、`column`（1-based）、`severity`
（`error` / `warning`）、`code`（警告用 `GDScriptWarning` 稳定名；错误统一 `parse_error`）、`message`；
顶层 `error_count`、`warning_count`、`truncated`、`reason`（可选）。

规则：

- 解析 + 静态分析（`GDScriptParser` + `GDScriptAnalyzer`），不执行脚本，不加载脚本的 `_init` / `_ready`；
- GDScript 用引擎解析器，禁止用正则猜语法；
- 单文件读取上限 4 MiB；超过返回 `too_large`，不截断后假装检查过；
- `paths` 为空且没有编辑场景时返回空结果 + `reason`，不返回成功但无信息的假象。

错误：`path_denied`、`not_found`、`too_large`、`decode_failed`、`parse_failed`、`invalid_params`。

### 3.4 `scene.query`

参数：

| 参数 | 类型 | 必填 | 说明 |
|---|---|---|---|
| `root` | string | 否 | 逻辑根路径；默认当前场景根 |
| `depth` | int | 否 | 默认 2，范围 0..8 |
| `include_properties` | bool | 否 | 默认 false；true 时返回属性快照 |
| `include_handles` | bool | 否 | 默认 false；true 时给当前编辑场景的每个返回节点附 `handle`；不能与 `scene_path` 同用 |
| `scene_path` | string | 否 | `res://` 场景文件；给出时**只读加载**该 PackedScene，不改变编辑器当前场景 |

返回：`nodes[]`，每项 `path`（逻辑路径）、`type`、`name`、`children_count`，
可选 `properties`、`handle`；顶层 `scene_path`、`truncated`、`next_cursor`、`source`
（`edited_scene` / `packed_scene`）。

规则：

- `scene_path` 存在时用 `PackedScene::get_state()` 只读遍历，不实例化、不执行脚本、
  不进入编辑器场景树，不产生句柄，不写 `UndoRedo`；G0 用它检查刚由 patch 写出的 `player.tscn`；
- `scene_path` 不存在时只读当前编辑场景；没有打开场景返回 `precondition_failed`；
- 属性只返回值：基础类型原样，`Vector2/3/4`、`Color`、`Rect2` 转数组/字符串，
  `Object*` 只回 `{type, path/id?}`，绝不回裸指针；不可序列化属性跳过并在 `warnings` 说明；
- 节点上限 2000，超过用 `next_cursor` 分页；不静默截断。

只读；不创建句柄，不修改场景。G3 才引入批量 `scene.mutate`。

错误：`path_denied`、`not_found`、`precondition_failed`（没有当前场景且未给 `scene_path`）、
`too_large`。

### 3.5 `runtime.run`

一个工具承担 G0 的启动、查询、截图、停止四个动作，避免在只有 5 个工具时再造一个生命周期工具。

参数：

| 参数 | 类型 | 必填 | 说明 |
|---|---|---|---|
| `run_id` | string | 否 | 省略 = 启动新进程；给出 = 查询/操作该次运行 |
| `scene` | string | 否 | 启动时的场景；默认项目主场景 |
| `timeout_ms` | int | 否 | 从启动算起的总超时，默认 15000，上限 120000 |
| `ready_marker` | string | 否 | 日志中出现该子串即视为 ready；默认空 = 首帧后 500 ms |
| `capture` | bool | 否 | 查询时是否截图，默认 true |
| `stop` | bool | 否 | 查询时是否停止进程，默认 false |
| `args` | string[] | 否 | 传给游戏的参数，禁止 shell 拼接 |

启动调用返回：`run_id`、`status`（`starting`）、`pid`（有则给）、`started_at_ms`。

查询调用返回：`run_id`、`status`（`starting` / `ready` / `exited` / `timeout` / `stopped`）、
`exit_code`（若已退出）、`logs_tail`（最多 200 行）、`errors`、
`screenshot`（`path` + `mime` + `width` + `height`；headless 无渲染时 `unsupported`、
`reason="no_renderer"`）、`elapsed_ms`。

行为：

- 用 `OS::create_process` 启动**同一引擎二进制的非编辑器模式**（`--path <project>`，
  不传 `--editor`），不经过 shell、不做字符串拼接；
- 启动参数带 `--agent-runtime-port=<loopback-port>`、`--agent-run-id=<run_id>`、
  `--agent-runtime-token=<one-time-token>`；token 只存在内存，不写日志；
- 游戏进程里的同一模块启动**最小 runtime 端点**：只绑定 `127.0.0.1`，只接受一个编辑器连接，
  只提供 `runtime.ready` / `runtime.logs` / `runtime.capture` / `runtime.quit` 四个方法
  （这是 G0 历史契约；G4/G66–G71 已扩展端点，现状见 `docs/08` 与 `runtime_server.cpp`）；
  不暴露通用工具调用、不读写项目文件、不接受任意命令；
- 启动后立即返回 `run_id`，不阻塞编辑器主线程；后续用同一工具轮询；
- `ready_marker` 出现在日志尾部即 `ready`；为空时首帧后 500 ms 视为 ready；
- 截图由游戏端点写 `user://agent_runs/<run_id>/capture.png`，返回 `path` 与 `mime`；
  文件不存在或端点不可用明确 `unsupported`，不返回空字符串冒充成功；
- `logs_tail` 从游戏端点环形缓冲读取；端点不可用时退回读 `user://logs/godot.log`，
  并在 `warnings` 说明来源；
- `stop=true` 或超时：先发 `runtime.quit`，宽限 2 s，再杀进程树；必须收尸；
- 编辑器退出/模块反初始化时杀掉所有 `run_id` 进程，不允许孤儿；
- `logs_tail` 是环形缓冲，超过 200 行只保留尾部并置 `truncated=true`；
- 启动失败返回 `process_failed`，不留下 `run_id`。

G0 的游戏端点刻意只做“看和停”，不做输入/时间/命令桥；那些属于 G4，不能提前塞进
`runtime.run` 的隐藏参数。

错误：`precondition_failed`（没有项目/主场景）、`process_failed`、`timeout`、
`not_found`（run_id 不存在）、`unsupported`（headless 截图）。

## 4. G0 验收

在空 Godot 项目上执行一条固定任务：

1. `workspace.read("project.godot")` 成功；
2. `workspace.apply_patch` 写入 `player.tscn` 与 `player.gd`，`dry_run` 不落盘；
3. 再应用一次同一 patch，返回 `already_applied=true` 且 `applied=false`，文件 sha256 不变；
4. 手工把文件改成第三方内容后再应用，返回 `conflict`，文件不被覆盖；
5. `workspace.diagnostics("player.gd")` 返回 0 error；
6. `scene.query(scene_path="res://player.tscn")` 能看到 `Player` 节点，且编辑器当前场景不被切换；
7. `runtime.run` 启动游戏，`ready_marker="player_ready"` 命中，`capture=true` 截图落盘；
8. 用同一 `run_id` 查询并 `stop=true`，退出码可读、无孤儿进程；
9. 重复运行 3 次，无编辑器崩溃；
10. 记录 dispatch p50/p99、runtime 本地端点 RTT p50/p99、patch 1 MB 耗时、空闲帧开销。G0 没有外部 JSON-RPC；这里的 RTT 指 `runtime.run` 到游戏端点一次请求/响应的本机耗时，**不含截图 PNG 编码/落盘**（截图耗时单列为 `capture_p99_us`）。

通过标准：10/10；任何一项失败不得用“部分成功”记账。截图在 headless 下必须明确
`unsupported`，不能算 7 通过；真窗口才验截图。

## 5. 性能预算（G0 先测，不先优化）

| 指标 | 目标 |
|---|---|
| 工具分发 p50 / p99 | ≤30 µs / ≤150 µs |
| 本机 RTT p99（runtime 端点，单帧轮询） | ≤20 ms |
| 空闲帧额外开销 p50 / max | ≤20 µs / ≤100 µs |
| 1 MB 文本 patch | ≤30 ms（p50） |
| `scene.query` 1000 节点（热缓存）p50 / p99 | ≤5 ms / ≤8 ms |

`scene.query` 的冷加载（首次从磁盘解析 1000 节点 `.tscn`）单列记录，不混入热缓存 p50/p99；
G0 实测冷加载约 14–22 ms，热缓存 p50 约 2.1–4.9 ms。预算取 5 ms 是按实测校准后的上限。

## 6. G0 明确不做

- 不接真模型；先用手工构造的 `ToolCall` 跑通；
- 不做完整 Workbench，只做状态 + 输入 + 最近调用；
- 不做 `scene.mutate` / `resource.mutate` / Git 检查点；
- 不做 MCP / 外部 JSON-RPC 兼容层；
- 不做运行中 C++ 热替换；
- 不做任意 shell、任意方法反射、任意内存写。
