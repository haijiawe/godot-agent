# G83/G84：schema 可读性、snapshot 精简、跨场景原子与 deterministic drag

> 状态：已完成并真机验收。工具面仍是 **105 个 / 12 个能力位**，没有新增产品工具；
> G85 复核后为 **106 个**（新增 `runtime.scene`，见 [90-g85-engine-coverage-audit.md](90-g85-engine-coverage-audit.md)）。
> `serverInfo.version` 从 `2.0.0` 升到 **`2.1.0`**。
> 构建：editor `%TEMP%\g84-build-3.log` EXIT=0（14.46 s）；
> 真机：G83 schema **20/0**、G82 fast-read **22/0**、G7 PASS、
> G64 **53/0**、G55 **22/0**、G52 3D 拖拽回归 PASS。

## 1. 这轮补了什么

| 缺口 | 做法 | 判据 |
|---|---|---|
| 工具参数只有类型，没有 `enum`/说明 | `ParamSpec` 增加 `description` 与 `enum_values`，生成器、`tools/list`、`agent/snapshot`、引擎内 LLM schema 全部输出 | `workspace.read.mode=bogus` 回 `invalid_params`，`data.expected` 列出合法值 |
| 每次 snapshot 都带两份 70 KB 工具列表 | 外部 `agent/snapshot` 默认 compact：只留 `tools`，加 `deduped=true`；`legacy=true`/`dedupe=false` 回旧形状 | 默认快照 142,008→**71,310 bytes**，G7/G82 旧断言仍过 |
| grouped 状态机内部过渡被记为“不可编辑” | 探针确认 `resolve_nested_state_machine()` 已覆盖 grouped；只补回归，不改产品代码 | G64 新增 grouped state/transition 3 项 |
| `scene.batch` 逐场景保存，失败留下半批文件 | 新增 `atomic=true`：先全部 load/mutate/repack 到内存，全部成功后再逐个保存；保存失败用保存前字节回滚已写场景 | G64 用 ACL 拒绝第二场景写目录，第一场景 SHA-256 恢复原值 |
| 3D `drag` 只注入指针，gizmo 命中后结果不确定 | `drag` 增加 `deterministic=true`：命中 16 px 内的平移箭头后，按轴调用既有 `translate` 变换并回读 | G55 命中箭头、0.5 单位位移、未命中回 `gizmo_not_hit` |

## 2. G83：参数 `enum` 与说明

### 2.1 契约层

`engine/modules/agent/core/tool.h` 的 `ParamSpec` 新增：

```cpp
String description;
Vector<String> enum_values;
ParamSpec with_description(const String &p_description);
ParamSpec with_enum(std::initializer_list<const char *> p_values);
```

`ToolRegistry::validate_args()` 在字符串类型匹配后做大小写敏感的精确匹配；
非法值回 `invalid_params`，`data` 带 `param`、`expected="one of: ..."`、`got`、
`reason="value not in enum"`。

`tools/gen-tool-specs.py` 的 `PARAM_KEYS` 支持 `description` 与 `enum`，并校验：

- `enum` 只能用于 `type="string"`；
- 至少 1 项、无重复；
- 默认值必须在 `enum` 内。

生成的 `register_tools.cpp` 追加 `.with_description(...)` / `.with_enum({...})`。

### 2.2 输出面

同一份 spec 同时进入四个消费方：

| 消费方 | 字段 |
|---|---|
| `tools/list` / `tools/call` 的 MCP `inputSchema.properties.<param>` | `description`、`enum` |
| `agent/snapshot` 内部 `tools[].params[]` | `description`、`enum` |
| 引擎内 LLM `_build_tools()` 的 function schema | `description`、`enum` |
| 生成器校验 | 类型/非空/重复/默认值 |

`ParamType::FLOAT` 在 `tool_to_dict()` 里输出 `type="number"`。MCP `_input_schema()`
和引擎内 LLM `_build_tools()` 早期只处理 `int`，`number` 落进 `else` 被写成
`"string"`；G83 用 `editor.view.drag_distance` 抓到后，两处都补了 `number` 分支。
任何新的 schema 消费方都必须显式处理 `number`，不能依赖兜底 `else`。

已补的高频参数：`workspace.read.mode`、`workspace.search.mode`、`editor.undo.mode`、
`runtime.wait.mode`、`runtime.input.kind`、`runtime.object.kind`、`script.format.mode`、
`scene.batch.kind`、`animation.tree_graph.kind`、`engine.object.kind`；
`scene.batch.atomic` 与 `editor.view.deterministic` 也在这一轮补了说明。

### 2.3 行为变化

enum 校验是**大小写敏感**的精确匹配。此前部分实现内部会 `to_lower()`，所以
`FILE` / `UNDO` 这类大写值可能先被 schema 拒绝。现有测试只覆盖小写；如果真实客户端
依赖大写，需要另开一条“归一化后再校验”的变更，不要直接放宽 enum。

## 3. G83：`agent/snapshot` 默认 compact

### 3.1 默认形状

```json
{
  "tools": [ ... 105 个工具 ... ],
  "deduped": true,
  ... mode/tier/project_root/call_count/last_call/runtime 等 ...
}
```

不再返回与 `tools` 重复的 `capabilities`。旧客户端传 `params.legacy=true`，或
`params.dedupe=false`，拿回：

```json
{
  "capabilities": [ ... ],
  "tools": [ ... ],
  ... 其余字段 ...
}
```

`dedupe=true` 仍是 compact。`legacy` / `dedupe` 不是 BOOL 时，IO 快路径回落主线程，
由主线程按默认 compact 处理。

### 3.2 缓存

主线程同时构建 full/compact 两份缓存，`_publish_snapshot_result(full, compact)`
一次发布；`_invalidate_snapshot_result()` 同时失效。fast path 仍然只在授权、
请求队列空、主线程无在途、generation 一致、待发响应未超限时命中。

### 3.3 实测

| 响应 | 字节数 | p50 | p95 |
|---|---:|---:|---:|
| full（`legacy=true`） | 142,008 | — | — |
| 默认 compact | **71,310** | 653.6–713.5 µs | 2,121.2–2,127.7 µs |
| `tools/list` | 70,697 | 369.0–514.2 µs | 2,034.0–2,045.3 µs |

对比 G82：full p50 2,049.5 µs、dedupe p50 1,277.2 µs；G83 的默认 compact 把
“要不要去重”从调用方选择变成默认路径。p95 仍在 2.1 ms 左右，主要受 Windows
调度与客户端读取影响，不能宣称“稳定亚毫秒”。

## 4. G84：grouped 分组内部过渡

旧文档说 grouped 分组内部过渡不可编辑。真机探针用
`tests/fixtures/g25-project/g25_tree.tscn`：

1. `scene.open`；
2. `animation.tree_graph machine.set state_machine_type=grouped`；
3. `state.add state=GroupJump animation=idle` → `added=true`；
4. `transition.add from=Idle to=GroupJump xfade_ms=150` → `added=true`；
5. `state_machine.transition_count >= 3`；
6. `animation.tree_query` 读到 `state_machine_type=grouped`。

结论：`resolve_nested_state_machine()` 会遍历任意 `AnimationNodeStateMachine`，
grouped 已经在覆盖范围内，**不需要改产品代码**。G64 增加三项断言：
grouped 接受 state、grouped 接受 transition、transition 可见。

## 5. G84：`scene.batch atomic=true`

### 5.1 两阶段

`engine/modules/agent/scene/scene_batch_tools.cpp`：

1. **准备阶段**：对每个 `res://*.tscn` 先读取原始字节，再 load → instantiate →
   找 `node` → 应用全部 operations → `PackedScene::pack`。任何一步失败都直接返回，
   `committed=false`，磁盘未写。
2. **提交阶段**：全部准备成功后才逐个 `ResourceSaver::save`。任一保存失败，按
   准备阶段保存的原始字节恢复已经写过的文件，`rolled_back=true`；
   恢复失败的文件列进 `rollback_failed`。
3. `save=false` 或 `dry_run=true` 只做准备阶段，返回 `would_commit=true`。

返回字段：`atomic`、`committed`、`prepared_count`、`saved_count`、
`saved_before_rollback`、`rolled_back`、`rollback_failed`、`failure_path`、
`commit_error`，每个场景条目带 `prepared` / `saved` / `rolled_back`。

### 5.2 边界

- 只覆盖 `scene.batch` 的 TileMap/GridMap cell 操作；G96 起 `scene.batch kind=node` 补了常用场景图结构操作，但仍不是任意 Object/Resource 属性或脚本实例事务；
- 32 个场景、512 个 operation 的上限不变；
- 不提供跨场景 `UndoRedo`；`undo_note` 明确说明；
- 原始字节备份在内存里，单场景过大时仍受 32 个场景上限约束；
- 回滚只保证写回原始字节，不保证文件 mtime/资源缓存自动刷新；调用方需要重新
  `scene.open` 或让编辑器重新导入。

### 5.3 真机判据

G64 先跑一次 `atomic=true` 成功批（`committed=true`、`saved_count=2`），
再用 Windows ACL 拒绝 `locked/` 目录的 `(WD)` 权限，让第二个场景保存失败：

- `committed=false`；
- `rolled_back=true`；
- `saved_before_rollback=1`；
- 第一个场景保存前后的 SHA-256 完全一致；
- 恢复 ACL 后临时目录可正常清理。

## 6. G84：`editor.view drag deterministic=true`

### 6.1 语义

仅 `space=3d` 生效：

1. 要求至少一个选中 `Node3D`、3D 视口和可见 gizmo；
2. 把 `x/y` 从归一化坐标换成视口像素 `from`；
3. 对 x/y/z 三根平移箭头的抓取点做屏幕投影，取离 `from` 最近的一根；
   超过 16 px 回 `precondition_failed` + `reason="gizmo_not_hit"`，并带
   `hit_candidates` / `hit_screen` / `hit_distance_px`；
4. 命中后确定轴，距离用 `drag_distance`（非 0 时）；否则按 `to-from` 在该轴屏幕
   方向上的投影换算世界距离；
5. 复用既有 `translate` 路径：切换 move 模式、注入 gizmo press/motion/release、
   提交 `UndoRedo`、回读 `before/after/delta`；
6. 回包追加 `gizmo_hit=true`、`hit_axis`、`hit_distance_px`、`drag_distance`、
   `deterministic_drag=true`。

### 6.2 为什么不是“纯计算 Transform3D”

现有 `translate` 已经用 gizmo 抓取点投影 + 原生拖拽提交变换，能保证撤销栈与
编辑器行为一致；再写一条纯数学路径会与 gizmo 的实际轴向/吸附/工具模式分叉。
`deterministic=true` 只是把“命中哪根轴”变成显式判据，变换仍由同一条既有路径执行。

### 6.3 测试

G55 先 dry-run `translate axis=x` 拿到 `normalized_start`（箭头抓取点的归一化坐标），
再用它作为 `drag` 起点：

- `gizmo_hit=true`；
- `translated=true`；
- `delta[0]≈0.5`；
- 不传 `drag_distance` 时按 `to-from` 在轴方向的投影推导出非零距离；
- 在 `(0.02,0.02)` 起拖回 `gizmo_not_hit`。

## 7. 回归与未闭合

已跑：

| 套件 | 结果 | 日志 |
|---|---|---|
| G83 schema | 20/0 | `%TEMP%\g83-schema-8.log` |
| G82 fast-read | 22/0 | `%TEMP%\g84-g82-2.log` |
| G7 external | PASS | `%TEMP%\g84-g7-2.log` |
| G64 fourteen | 53/0 | `%TEMP%\g84-g64-7.log` |
| G55 3D translate/drag | 22/0 | `%TEMP%\g84-g55-3.log` |
| G52 editor drag | 13/0 | `%TEMP%\g84-g52-2.log` |
| G1 contract | 32/0（L2） | `%TEMP%\g84-g1-1.log` |
| G2 smoke | 103/0 | `%TEMP%\g84-g2-1.log` |
| G3 smoke | 187/0 | `%TEMP%\g84-g3-1.log` |
| G3b smoke | 102/0 | `%TEMP%\g84-g3b-1.log` |
| G76 tools | 167/0 | `%TEMP%\g84-g76-2.log` |
| `tools/check.py` | 105 tools / 12 capabilities / 95 Python files，OK | `%TEMP%\g84-check-4.log` |

G76 第一次跑出现 2 条 2D navigation 空路径失败（`g84-g76-1.log`），同二进制立即重跑
167/0；这是既有的 NavRegion 异步 iteration 时序抖动，不是本轮 schema/atomic/drag
改动引入的。不要把这次 flake 当成“G76 从未失败”。

性能基线存 `benchmarks/g83-final.json`；`benchmarks/latest.json` 已回退，避免把
一次基准运行混进功能提交。

未闭合：

- `agent/snapshot` 默认形状变化需要协议文档读者显式迁移；`legacy=true` 是兼容出口，
  不是长期双形状；
- enum 大小写敏感是否要归一化，未拍板；
- `scene.batch atomic` 在 G84 只覆盖 TileMap/GridMap；G96 起 `kind=node` 也走同一两阶段路径，但仍不覆盖任意引擎调用；
- `drag deterministic` 只覆盖平移箭头，旋转/缩放 gizmo 仍走各自的 `rotate`/`scale`；
- template 仍是 G82 产物，发布前需要重建。
