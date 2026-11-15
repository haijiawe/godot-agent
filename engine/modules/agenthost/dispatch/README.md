<!--
dir
purpose: 工具注册表、按名分发、批处理、取消、异步任务与每帧预算
owner: engine
layer: 2
depends: [protocol, handle, metrics]
forbidden: [io, editor]
-->
# engine/modules/agenthost/dispatch/ — 分发器

把"一帧里该执行哪些请求、按什么顺序、超时怎么办"这三件事收在一个地方。
`io/` 只负责把字节变成 `Dictionary`，`tools/` 只负责"给我参数我还你结果"，
中间的调度全在这里。

## 文件

| 文件 | 内容 |
|---|---|
| `tool_registry.h/.cpp` | `ToolDef` / `ParamSpec` 的静态声明表、参数校验、JSON Schema 生成 |
| `dispatcher.h/.cpp` | `agenthost::RpcHandler` 的实现：握手、会话、入队、每帧执行 |

## 线程模型（这是本目录最重要的约束）

```
IO 线程                          主线程（每帧）
─────────                        ──────────────
收到帧 → on_message()             on_frame(budget_us)
  只做帧结构校验 + 入队             按预算出队 → 执行工具 → 经 RpcSink 回包
  不碰任何引擎 API                 不碰 socket 写（交给 sink）
```

**为什么 `on_message` 绝不执行引擎 API**：`SceneTree`、`Node`、`EditorInterface`
都只能在主线程访问。从 IO 线程直接读场景树，读到的是主线程正在改的树——
这是数据竞争，不是概率问题而是时间问题（docs/04 §3）。

**例外：内联模式。** `sink_ == nullptr` 时 `on_message` 直接执行并返回响应字典。
这条路只给单测和 `--headless` 自检用，因为它绕过线程边界。生产路径一定先
`set_sink()`。

## 每帧预算

`on_frame(budget_us)` 在**执行每个请求之前**检查预算，而不是执行完再看：
宁可这一帧少做一个请求，也不要做过一个之后才超预算。默认 4000µs
（`specs/capabilities.toml [quotas].main_thread_budget_us_per_frame`）。
剩余请求留在队列里，下一帧继续。

队列用"头指针 + 定期整体前移"（`_compact_queue`，队头积压到 128 才搬），
避免每条请求都 O(n) 搬移整个队列。

## 参数校验只做一次

`ToolRegistry::validate_args` 是**唯一**的校验点，工具实现里不再重复检查
类型/范围/必填。它同时负责：

1. 填默认值（工具的 `get("x", 默认)` 写法会让 schema 里报的默认值和实际行为分叉）；
2. 拒绝未知参数（额外参数几乎总是 agent 拼错名字，例如 `dryRun`；
   静默忽略会让它以为 `dry_run` 生效了）；
3. `null_means_absent = true`：显式 `null` 等同于没传（`specs/protocol.toml [params]`）。

**超界一律拒绝**（`out_of_range = "reject"`），只有 `limit` 例外：夹到上限并
通过 `ToolContext::args_clamped` 告诉工具实现置 `truncated = true`。
理由见 `specs/protocol.toml [params]` 的注释——静默夹取会让 agent 以为自己
看到了完整场景树，后续判断会连错一串。

## tools.list 的三档 detail

| `detail` | `result.tools` 形状 |
|---|---|
| 缺省 / `"params"` | 对象数组，字段见下（agent 握完手第一件事就要它） |
| `"names"` | 字符串数组，最省带宽，只够确认某工具在不在 |
| `"schema"` | 与 `params` 同形；`schema` 字段按契约允许暂时省略（完整 schema 走 `tools.schema`） |

**默认是 `params` 而不是 `names`**：agent 握手后的第一个问题永远是
"我能调什么、要传什么"。只给名字它还得再问一次，而这一轮往返几乎每次会话都发生。

`params` 档每项：

```json
{
  "name": "scene.tree.get",
  "summary": "读取场景树结构…",
  "capability": "scene.read",
  "tier": "T1",
  "undo": false, "dry_run": false, "async": false,
  "params": [
    { "name": "depth", "type": "int", "required": false,
      "default": 2, "description": "递归深度…", "min": 0, "max": 8 },
    { "name": "limit", "type": "int", "required": false,
      "default": 500, "clamp": true, "description": "最多返回节点数…",
      "min": 1, "max": 5000 }
  ]
}
```

键序固定为 `name, type, required, [default], [values], [clamp], description, [min], [max]`。

- `default` 只在该参数真的声明了默认值时出现（`dv_none()` 不算）。输出
  `"default": null` 会被 agent 读成"显式传 null 也能拿到这个默认值"。
- `values` 只在 `enum_values` 非空时出现，是按 `|` 切开的字符串数组、保持声明顺序
  （`["properties","methods","signals","constants","all"]`）。它和 `tools.schema` 里
  该参数的 `enum` 关键字取法逐字相同，两档不会对同一个参数给出不同说法。
  **不能省**：`"type": "enum"` 反推不出那 5 个合法词，猜错一个就是 `-32602`。
- `clamp` 只在 `clamp_high` 为真时出现，且只出 `true`（缺省即 false，输出
  `"clamp": false` 只是噪音）。它是"越界不报错、而是夹到上限"唯一的机器可读标志：
  没有它，agent 为了安全只会把 `limit` 写成 500，白白丢掉到 5000 的余量。
- `description` **总是**出现，没有说明时是空字符串：字段缺席时 agent 分不清
  "没写说明"和"这个参数不存在"。
- `min` / `max` 只对 `int` 且边界不是 `INT64_MIN` / `INT64_MAX` 时出现；
  `handle` 是引擎内部对象号，没有"合法区间"可言。
- `tier` 原样来自 `ToolDef::tier`；为 `nullptr` 时输出空字符串，**不补假层级**——
  层级决定 agent 敢不敢直接调用它，编一个 `"T1"` 比缺字段危险得多。
- `count` 恒等于**本次返回**的 `tools` 长度（`namespace` 过滤之后）。
- `etag` 未变时只回 `{"unchanged": true, "etag": …}`，不带 `tools` / `count`：
  出现这两个字段，调用方就得再判断"是空的还是没重算"。

## 错误码不许手写

所有错误码、`error_name`、`hint`、`retry` 都来自
`protocol/errors.gen.h`（由 `tools/gen-protocol.py` 从 `specs/protocol.toml` 生成）。
本目录里没有任何 `-32xxx` 字面量——`tools/check-layout.py` 会拒绝。

## 依赖方向

`dispatch/` **不认识任何具体工具**，也不认识 `io/` 和 `runtime/`：

- 工具由 `tools/builtin/` 提供，由 `runtime/` 在初始化时
  `register_builtin_tools(dispatcher.registry())` 灌进来；
- 出站由 `RpcSink`（`protocol/rpc_seam.h`）抽象，`io/` 实现它。

所以 `dispatch/` 可以脱离引擎单独测试（内联模式），也可以脱离 socket 存在。