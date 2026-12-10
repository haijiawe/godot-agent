# G20 ClassDB 反射与一次性引擎调用

> 后续变化：G23 新增 `engine.object` 持久对象句柄；G65 又把同一入口扩展为统一对象层（`attach/inspect` + 场景节点/资源/editor-only 单例）。当前产品工具 62，见 [28-g23-engine-object.md](28-g23-engine-object.md) 与 [69-g65-unified-object-layer.md](69-g65-unified-object-layer.md)。本文保留 G20 收口时的 44 工具口径与“不引入持久句柄”的当时决策。
>
> 状态：**已完成并真机验收**。新增 `engine.classdb` 与 `engine.call` 两个产品工具；产品工具从 42 增至 **44 个 / 12 个能力位**。真机 `tests/g20_engine.py` **50 项 0 失败**；同构建 G1/G2/G3/C6/G11/G15/G16/G17/G18/G19 回归全绿。本文记录契约、实现取舍、验收证据与明确边界。

## 1. 范围与取舍

G20 覆盖 v1 `engine` 反射域里最高频的两类需求：查 ClassDB 元数据、对一个类做一次实例化并调用一个方法。v1 的 `engine.create/call/set/get/release` 是持久句柄模型；v2 不引入第二套对象句柄，场景节点仍走 `scene.*` 的 `node` / 句柄，资源仍走 `resource.*` 的租约句柄。因此 G20 只做**一次性调用**，返回摘要而不是可复用对象。

| 工具 | 能力位 / 档 | 用途 | 不做 |
|---|---|---|---|
| `engine.classdb` | `editor.read` / T1 / editor-only | 列类、按子串过滤、只列可实例化类；描述类的方法/属性/信号/常量 | 不实例化；不读实例值；不列脚本类 |
| `engine.call` | `editor.control` / T3 / editor-only / `dry_run=true` | 实例化一个 ClassDB 类，可选设属性，调用一个方法，返回 JSON 安全结果 | 不返回持久句柄；不保存对象；不允许 `free` / `queue_free` |

两个工具都复用已有能力位，不新增第 13 个能力位。`engine.call` 是 T3：它可以执行任意 ClassDB 方法，副作用由方法本身决定，工具不承诺 `UndoRedo`。需要可撤销的场景/资源编辑仍走 `scene.mutate` / `resource.mutate` / `material.mutate`。

## 2. 契约

### 2.1 `engine.classdb`

| 参数 | 类型 | 必填 | 默认 | 约束 |
|---|---|---|---|---|
| `action` | string | 否 | `"list"` | `list` / `describe` |
| `query` | string | 否 | `""` | `list` 时大小写不敏感子串过滤 |
| `instantiable_only` | bool | 否 | `false` | `list` 时只保留 `can_instantiate()` 为真的类 |
| `limit` | int | 否 | 200 | 1..1000；`list` 返回排序后的前 N 个 |
| `class` | string | 否 | `""` | `describe` 必填 |
| `include_inherited` | bool | 否 | `true` | `describe` 是否含父类成员 |
| `include_methods` | bool | 否 | `true` | 是否返回方法 |
| `include_properties` | bool | 否 | `true` | 是否返回属性 |
| `include_signals` | bool | 否 | `true` | 是否返回信号 |
| `include_constants` | bool | 否 | `true` | 是否返回整数常量 |

`list` 返回：

| 字段 | 说明 |
|---|---|
| `action` | 固定 `"list"` |
| `classes` | `{name, inherits, instantiable}` 数组，按类名升序 |
| `matched` | 过滤后的类数 |
| `returned` | 本次返回数 |
| `total_classes` | 未过滤的 ClassDB 类总数 |
| `truncated` | `matched > returned` |

`describe` 返回 `class`、`inherits`、`instantiable`，以及可选的 `methods` / `properties` / `signals` / `constants`：

- 方法：`name`、`return_type`、`args[]`（`name/type`）、`default_args`、`flags`；过滤 virtual 方法。
- 属性：`name`、`type`、`usage`、`hint`、`hint_string`；过滤 `PROPERTY_USAGE_INTERNAL`、`GROUP`、`CATEGORY`、`SUBGROUP` 伪属性。
- 信号：`name`、`args[]`。
- 常量：只收 `Variant::INT`，字段 `name`、`value`、`enum`。

未知类 `not_found`，`data.class` 与 `fix` 可读；`describe` 缺 `class`、未知 `action`、`limit` 越界均为 `invalid_params`。

### 2.2 `engine.call`

| 参数 | 类型 | 必填 | 默认 | 约束 |
|---|---|---|---|---|
| `class` | string | 是 | — | 必须存在且 `can_instantiate()` |
| `method` | string | 是 | — | 实例必须实现该方法 |
| `args` | array | 否 | `[]` | 按顺序传给方法 |
| `properties` | object | 否 | `{}` | 调用前设置的属性，键必须在 `ClassDB::has_property` 中 |

返回：

| 字段 | 说明 |
|---|---|
| `class` | 类名 |
| `method` | 方法名 |
| `result` | JSON 安全化的返回值 |
| `properties` | 请求属性的回读字典 |
| `ms` | 从开始到调用完成的毫秒数 |
| `ok` | 固定 `true` |

`dry_run=true` 只校验类/属性/方法并返回 `dry_run=true` 与 `would_set`，不实例化、不调用。`args` 中的 `dry_run` 是非法参数——`dry_run` 是 `tools.call` 信封字段，不是工具参数。

返回值安全化规则：

- `Object*`：非空返回 `{type:"Object", class, instance_id}`；空对象返回 `null`。
- `Array` / `Dictionary`：递归转换，最多 256 项、深度 8；Array 超出部分追加 `{type:"truncated", dropped:N}`，Dictionary 超出部分写 `__truncated__=N`，深度超限返回 `{type:"truncated", reason:"max depth"}`。
- `Callable` / `Signal` / `RID`：转成字符串描述，不暴露内部指针。
- 其它 `Variant` 走 JSON 归一化。

拒绝 `free` / `queue_free`，返回 `invalid_params`，`data.reason="destructive lifecycle methods are not allowed"`。未知类 `not_found`；类不可实例化、属性不存在、方法不存在为 `precondition_failed`，`data.phase` 分别 `instantiate` / `set` / `call`。

## 3. 实现要点

`engine/modules/agent/engine/engine_tools.cpp`：

1. `ClassDB::get_class_list(LocalVector<StringName>&)` 取全量类名；过滤后排序，`limit` 取前 N 个。
2. `ClassDB::get_method_list/get_property_list/get_signal_list/get_integer_constant_list` 读取元数据；`include_inherited=false` 时传 `no_inheritance=true`。
3. `engine.call` 先 `ClassDB::class_exists` + `can_instantiate`；`dry_run` 分支在 `ClassDB::instantiate` 之前返回，避免 T3 预演产生对象。
4. 实例释放：`Ref<RefCounted>` 接管 RefCounted 的初始引用；raw `Object` 用 `memdelete`。设置属性失败、方法不存在等提前返回路径同样释放。
5. 属性设置前用 `ClassDB::has_property(cls, StringName(property))` 校验；`Object::set` 在 4.8 返回 void，不能靠返回值判断，实际效果由 `properties` 回读暴露。
6. 结果统一过 `_safe_value`，避免把引擎内部指针直接塞进 JSON。

## 4. 真机验收

`tests/g20_engine.py` 使用最小夹具 `tests/fixtures/g20-project`，只验证 ClassDB 与一次性调用，不依赖场景/资源。

| 组 | 断言 |
|---|---|
| 工具面 | `engine.classdb`、`engine.call` 可见；44 个工具 |
| 列类 | `limit=3` 返回 3 个且升序；`truncated=true`；全量类数 >500；`query=node2d` 大小写不敏感命中；`instantiable_only` 全部为真 |
| 描述 | `Node` 的 `inherits=Object`、`instantiable=true`；含 `get_name/add_child`；不含继承的 `get_instance_id`；含 `name` 属性；过滤 `Thread Group` 等伪属性；含 `ready` 信号与常量；参数类型是字符串 |
| 描述开关 | `include_methods=false` 时方法为空、属性仍在 |
| 参数边界 | 未知类 `not_found`；缺 `class`、未知 `action`、`limit=0/1001` 均 `invalid_params` |
| 调用成功 | `Node/get_class` 返回 `"Node"`；`Node/set_name` 先设 `name=Before` 再设 `G20`，回读 `G20`，void 返回 `null`；`has_method` 正确传参 |
| 返回值 | `get_parent` 返回 `null`；`get_children` 返回 `[]`；均不泄漏对象句柄 |
| dry-run | 返回 `dry_run=true`、`would_set=["name"]`、无 `result` |
| 失败路径 | `CanvasItem` 不可实例化 → `precondition_failed`；缺方法 → `precondition_failed` + `phase=call`；未知属性 → `precondition_failed` + `phase=set`；`queue_free` → `invalid_params`；未知类 → `not_found`；缺 `method` → `invalid_params` |

结果：**50 passed / 0 failed**，日志 `%TEMP%\g20-test-4.out`。

同构建回归：

| 测试 | 结果 | 日志 |
|---|---|---|
| G1 | 83 PASS / 0；默认 46 / 只读 21 / 写档 36 / 危险 46 | `%TEMP%\g20-g1-5.out` |
| G2 | 103 PASS / 0；`product_tool_count=44` | `%TEMP%\g20-g2-6.out` |
| G3 | 187 PASS / 0；写档 35 / 只读 21 / 危险 35 | `%TEMP%\g20-g3-3.out` |
| C6 | 3/3；只读 12 / 写档 17 / 危险 24（两个新工具都 editor-only） | `%TEMP%\g20-c6.out` |
| G11 | 44 PASS / 0 | `%TEMP%\g20-reg-g11_workflow.out` |
| G15 | 113 PASS / 0 | `%TEMP%\g20-reg-g15_tilemap.out` |
| G16 | 106 PASS / 0 | `%TEMP%\g20-reg-g16_audio.out` |
| G17 | 112 PASS / 0 | `%TEMP%\g20-reg-g17_material.out` |
| G18 | 31 PASS / 0 | `%TEMP%\g20-reg-g18_logs.out` |
| G19 | 38 PASS / 0 | `%TEMP%\g20-reg-g19_script-2.out` |

无引擎校验：`python tools/check.py` → `tool-contracts: OK (44 tools, 12 capabilities)`、`python syntax: OK (27 files)`、`checks: OK`。

观测值（不是契约）：本机 ClassDB 共 1540 个类，`instantiable_only` 匹配 943；`Node` 自身 122 methods / 19 properties / 11 signals / 75 constants。这些数字会随引擎版本和模块变化，测试只断言结构与非空。

## 5. 发布包

G20 文档提交 `633f1cdc846b` 后生成 `dist/godot-agent-v2-633f1cdc846b.zip`：

| 项 | 值 |
|---|---|
| 大小 | 75,230,663 bytes |
| SHA-256 | `44028E7F6B77A6F6B2EA5C75FF7875ED585639009C8FC9841839C242ADBC35AD` |
| 包内主程序 SHA-256 | `F989AD5A4FC197E243C93AE590593097CEA84E6C11A9D0EE11AE78C3BE595AA2` |
| 工具数 | 44 |
| 条目数 | 282 |
| `--check --with-exe` | 11 项 PASS |

包内二进制从 `D:\godot-master\g20bin\godot-agent-v2\bin\godot.windows.editor.x86_64.exe` 运行：

| 测试 | 结果 | 日志 |
|---|---|---|
| G20 | 50 PASS / 0 | `%TEMP%\g20-package-g20_engine.out` |
| G18 | 31 PASS / 0 | `%TEMP%\g20-package-g18_logs.out` |
| G19 | 38 PASS / 0 | `%TEMP%\g20-package-g19_script.out` |

## 6. 明确未覆盖

- 不提供持久对象句柄，不能跨调用持有 `engine.call` 实例；需要持久对象请用 `scene.*` 节点句柄或 `resource.*` 资源句柄。
- 不覆盖 v1 的 `engine.create` / `engine.set` / `engine.get` / `engine.release` 五步模型；这些能力由 scene/resource 域的高层工具承担。
- 不执行脚本类方法（GDScript 走 `script.run`）；只做 ClassDB 原生类。
- `Object::set` 的运行时类型失败不可直接判定，工具以 `properties` 回读作为实际结果；调用方应检查回读值。
- `engine.call` 是 T3 原语，方法内部副作用不进入 `UndoRedo`；这是风险边界，不是缺陷。
- 返回值里的 `Object` 只是摘要；若方法返回一个未被释放的 raw Object，工具无法安全接管其生命周期，文档明确不承诺释放该对象。
