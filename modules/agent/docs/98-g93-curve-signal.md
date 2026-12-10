# G93 曲线资源与场景信号发射

> 状态：已实现并真机验收。工具面 114→116（`curve.mutate`、`scene.signal`）；T2 50→51，T3 26→27，能力位仍 12。`tests/g93_curve_signal.py` headless / 窗口各 54/0。

## 1. 为什么补这两个口

G91/G92 之后，v1 对照里仍有两个明确的语义缺口：

- `Curve` / `Curve2D` / `Curve3D` 只能通过 `resource.query/mutate` 改属性，不能创建点、批量替换点、按索引增删点或采样。曲线是动画、路径、程序化参数最常见的数据结构，缺一个批量点编辑口会让 agent 退回逐属性 `resource.mutate`。
- `scene.mutate connect` 已经能建立信号连接，但没有任何产品工具能真正发射信号。连接图查询只能证明“接了”，不能证明“接通”；脚本/交互回归需要一个受确认门约束的发射入口。

两项都按 v2 的“语义工具 + 通用导轨 + 窄口”处理：不恢复 v1 的逐点/逐信号低层工具，而是在一个 action 入口里覆盖完整生命周期。

## 2. `curve.mutate`

能力位 `resource.write`，T2，main 线程，`dry_run`，`editor_only=false`。动作：

| action | 作用 |
|---|---|
| `create` | `curve_type=curve|curve2d|curve3d`，默认 `curve3d`；返回会话句柄 |
| `load` | 从 `res://` `.res/.tres` 加载并租用句柄；按资源实际类型识别 |
| `get` | 返回点数量、烘焙参数、可选点预览（`include_points`、`point_limit`） |
| `set` | 改 `bake_interval`（2D/3D）、`bake_resolution`/`min_value`/`max_value`（Curve）、`closed`/`up_vector_enabled`（3D） |
| `points_set` | 一次性替换全部点；1..512 个点 |
| `point_add` | 插入一个点；2D/3D 支持 `index`，Curve 按时间插入并拒绝 `index` |
| `point_set` | 按索引替换一个点；Curve 的 `set_point_offset` 会重排，返回新索引 |
| `point_remove` | 按索引删除一个点 |
| `clear` | 清空全部点；动态确认门 |
| `sample` | 按 offsets 采样；Curve 用时间，2D/3D 用 `sample_baked` 距离 |
| `save` | 保存 `.res/.tres`；输出路径与目标分离，动态确认门 |

点形状：

- `Curve`：`time`/`value`，或 2 数值 `position`；可选 `left_tangent`、`right_tangent`、`left_mode`、`right_mode`（`free|linear`）。
- `Curve2D`：`position`，可选 `in`/`out`。
- `Curve3D`：`position`，可选 `in`/`out`/`tilt`。

实现复用 `asset_tools.cpp` 既有的 `resolve_handle`、`lease_resource`、`check_save_path`、`check_overwrite`、`read_int_arg`、`read_number`、`read_vec2/read_vec3`、`vec2_json/vec3_json`。`save` 分支只按句柄解析目标，避免把输出 `path` 当成第二个资源目标；这是 G91 已经踩过的坑。

边界：

- `points_set` 空数组或超过 512 个点直接 `invalid_params`；
- `point_limit` 0..256，默认 64；
- `bake_interval` 0.001..100，`bake_resolution` 1..1000；
- 类型不匹配的字段（例如 Curve 传 `closed`、Curve3D 传 `bake_resolution`）拒绝，不做静默忽略；
- `clear`/`save` 先 dry-run，再 `confirmation_required`，`confirm=true` 才落地；
- 句柄过期/不存在仍返回 `stale_handle` / `not_found`，不新增错误码。

## 3. `scene.signal`

能力位 `scene.write`，T3，main 线程，`editor_only=true`，`dry_run=true`，`requires_confirmation=true`，不写 `UndoRedo`（发射信号不是场景结构变更）。

参数：

- `node` 或 `handle` 恰好一个；`node` 必须是 `/root/<当前编辑场景根>` 下的逻辑路径；
- `signal` 必填，必须是目标节点 `get_signal_list()` 声明的信号；
- `args` 数组可选，按声明顺序传 Variant，不做脚本类型强转。

校验与返回：

- 信号不存在、参数个数不在 `min..max`、节点不存在、`node`/`handle` 同时给，都返回 `invalid_params` 并带 `expected`/`got`/`fix`；
- dry-run 只返回 `would_emit=true`，不调用连接方法；
- 实发调用 `Node::emit_signalp`，返回 `emitted=true`、`args_count`、节点逻辑路径与类型；
- 不缓存连接状态；连接是否存在由 `scene.query include_connections` 独立读取，避免把“发射成功”误当成“方法已执行”。

测试夹具用 `@tool` GDScript（`tests/fixtures/g93-project/main.gd`）暴露 `ping` 信号和 `on_ping` 方法，`on_ping` 递增 `@export var hits`。`scene.mutate connect` 建立连接后，`scene.signal` 发射并回读 `hits`。这里必须用 `@tool`：编辑器里非 tool 脚本的方法不会被执行，这是真机调试时确认过的行为。

## 4. 验收

- `tests/g93_curve_signal.py`：54 项，headless 54/0，窗口 54/0。
- 覆盖：工具注册 116 与两项可见；信号确认门/dry-run/实发/错误 arity/未知信号/未知节点；Curve3D 创建、点替换、插入、修改、删除、烘焙参数、采样、保存/重载/清空；Curve（1D）点与切线模式、采样、烘焙分辨率/值域；Curve2D 点、采样与 baked length；非法类型/索引/句柄/动作。
- 回归：G3 187/0、G64 53/0、G65 75/0、G76 167/0、G80 network 21/0、G88 44/0、G91 32/0（headless，5 skip）、G92 27/0。
- 构建：编辑器 `%TEMP%\g93-build-2.log` EXIT=0；`template_debug` `%TEMP%\g93-template-1.log` EXIT=0。
- 契约：`python tools/check.py` → 116 tools / 12 capabilities，103 Python 文件；`python tools/gen-tool-specs.py --check` OK。

## 5. 计数

- 产品工具：114→116。
- T1 38 / T2 50→51 / T3 26→27。
- 能力位：12（不变）。
- G3 夹具编辑器可见数：写档 86→87，危险档 86→87（G3 测试进程的 host tier 是 write，T3 的 `scene.signal` 不会出现在该 session；不要拿产品总数 116 代替这个口径）。
- G93 真机 danger session 的 `tools/list` 为 116，包含 `scene.signal`。
