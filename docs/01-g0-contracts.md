# 01 · G0 契约：五个工具与一条闭环

> 状态：**契约，未实现**。G0 只验证“能生成、能改、能跑、能看”这一条纵向链路。
> 代码与本文冲突时，先改本文并说明理由，再改代码；不要用实现反过来定义契约。

## 1. 模块边界

```text
engine/modules/agent/
├── config.py / SCsub
├── register_types.{h,cpp}     SCENE 级注册 AgentHost 单例
├── core/                      会话、能力位、错误码、取消令牌
├── tools/                     ToolRegistry、ToolCall/ToolResult、5 个 G0 工具
├── scene/                     场景快照与句柄（只读）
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
    bool dry_run = false;
    bool confirmed = false;
    uint64_t deadline_ms = 0;
};

struct ToolResult {
    bool ok = false;
    Dictionary data;
    int code = 0;              // 0 = ok；其余见 core/errors.h
    String message;
    uint64_t undo_seq = 0;     // 0 = 无撤销事务
    int64_t elapsed_ms = 0;
    Array warnings;
};
```

规则：

1. `dry_run` 默认 `true`，写工具必须支持；只读工具可忽略。
2. 写工具必须声明 capability；未授权时工具不出现在 `tools.list`。
3. 不可撤销操作必须 `confirmed=true`，否则返回 `confirmation_required`。
4. 返回值只放模型需要的最少字段；长文本必须带 `truncated` / `next_cursor`。
5. 错误用稳定 code，不把 C++ 异常/断言文本直接回给模型。

## 3. 五个工具

### 3.1 `workspace.read`

参数：

| 参数 | 类型 | 必填 | 说明 |
|---|---|---|---|
| `path` | string | 是 | `res://` 或项目根相对路径；拒绝 `..` 越界 |
| `offset` | int | 否 | 字符偏移，默认 0 |
| `limit` | int | 否 | 最多返回字符数，默认 12000，上限 64000 |

返回：`path`、`text`、`encoding`、`bytes`、`truncated`、`next_offset`。

错误：`path_denied`、`not_found`、`too_large`、`decode_failed`。

### 3.2 `workspace.apply_patch`

参数：

| 参数 | 类型 | 必填 | 说明 |
|---|---|---|---|
| `patch` | string | 是 | 统一 Diff；支持多文件、新增/删除/修改 |
| `dry_run` | bool | 否 | 默认 true；true 时只返回预览，不落盘 |
| `confirm` | bool | 否 | 非 dry_run 时必须显式 true |
| `base_hashes` | object | 否 | path → sha256；用于调用方锁定的旧内容 |

返回：`files[]`（path、action、added、removed、hunks）、`conflicts[]`、
`preview`（前 200 行）、`checkpoint_id`（G2 起）。

冲突规则：

- 应用前重新读文件，计算 `sha256` 与 `mtime`；
- 与 `base_hashes` 不一致 → `conflict`，整批不写；
- 文件在 patch 期间被外部修改 → 重读后重试一次，仍冲突则失败；
- 写入使用同目录临时文件 + 原子替换，不直接截断目标文件。

G0 的 `apply_patch` 只处理 UTF-8 文本；二进制/编码不支持时明确报错。

### 3.3 `workspace.diagnostics`

参数：`paths`（string[]，可空；空表示当前编辑场景相关脚本）。

返回：`diagnostics[]`，每项 `path`、`line`、`column`、`severity`、`code`、`message`；
顶层 `error_count`、`warning_count`、`truncated`。

实现要求：只做解析/静态检查，不执行脚本；GDScript 解析失败必须带回行列。

### 3.4 `scene.query`

参数：`root`（string，默认当前编辑场景根）、`depth`（int，默认 2，最大 8）、
`include_properties`（bool，默认 false）。

返回：`nodes[]`，每项 `path`（逻辑路径）、`type`、`name`、`children_count`，
可选 `properties`（只读快照）；顶层 `scene_path`、`truncated`、`next_cursor`。

只读；不创建句柄，不修改场景。G3 才引入批量 `scene.mutate`。

### 3.5 `runtime.run`

参数：

| 参数 | 类型 | 必填 | 说明 |
|---|---|---|---|
| `scene` | string | 否 | 要运行的场景；默认项目主场景 |
| `timeout_ms` | int | 否 | 默认 15000，上限 120000 |
| `capture` | bool | 否 | 启动后是否截图，默认 true |
| `args` | string[] | 否 | 传给游戏的参数，禁止 shell 拼接 |

返回：`run_id`、`started`、`exit_code`（若已退出）、`logs_tail`、`errors`、
`screenshot`（`path` + `mime`；headless 无渲染时明确 `unsupported`）。

行为：

- 用 `OS::execute`/`create_process` 启动**同一引擎二进制**的游戏进程，不经过 shell；
- 启动后最多等 `timeout_ms`；超时先请求退出，再强杀进程树；
- 不阻塞编辑器主线程；日志与截图通过游戏进程的 agent 端点回传；
- 每次调用必须收尸，失败也要 `stop`，不允许孤儿进程。

## 4. G0 验收

在空 Godot 项目上执行一条固定任务：

1. `workspace.read("project.godot")` 成功；
2. `workspace.apply_patch` 写入 `player.tscn` 与 `player.gd`，`dry_run` 不落盘；
3. 再应用一次同一 patch，必须报 `conflict` 或 `already_applied`，不得重复写；
4. `workspace.diagnostics("player.gd")` 返回 0 error；
5. `scene.query` 能看到 `Player` 节点；
6. `runtime.run` 启动游戏，日志出现 `player_ready`，截图落盘；
7. 重复运行 3 次，无孤儿进程、无编辑器崩溃；
8. 记录 dispatch p50/p99、RTT p50/p99、patch 1 MB 耗时、空闲帧开销。

通过标准：8/8；任何一项失败不得用“部分成功”记账。

## 5. 性能预算（G0 先测，不先优化）

| 指标 | 目标 |
|---|---|
| 工具分发 p50 / p99 | ≤30 µs / ≤150 µs |
| 本机 RTT p99 | ≤5 ms |
| 空闲帧额外开销 p50 / max | ≤20 µs / ≤100 µs |
| 1 MB 文本 patch | ≤20 ms |
| `scene.query` 1000 节点 p50 / p99 | ≤3 ms / ≤8 ms |

## 6. G0 明确不做

- 不接真模型；先用手工构造的 `ToolCall` 跑通；
- 不做完整 Workbench，只做状态 + 输入 + 最近调用；
- 不做 `scene.mutate` / `resource.mutate` / Git 检查点；
- 不做 MCP / 外部 JSON-RPC 兼容层；
- 不做运行中 C++ 热替换；
- 不做任意 shell、任意方法反射、任意内存写。
