# 22 · G17 高层材质域

> 状态：**已完成并真机验收**。新增 `material.query` / `material.mutate` 两个产品工具；产品工具从 37 增至 **39 个 / 12 个能力位**。真机 `tests/g17_material.py` **112 项 0 失败**，同构建 G1/G2/G3/G11/C6/G15/G16 回归全绿。本文记录契约、实现取舍、验收证据与明确未覆盖项。

## 1. 目标与边界

G17 补的是“游戏内容生产面”的材质能力，不是把 v1 的 3 个 `resource.material.*` 工具原样搬过来。

做：

- 按路径或会话句柄读取任意 `Material` 的属性；
- 读取 `ShaderMaterial` 的 shader 与 uniform 参数；
- 创建材质、批量改属性、设置/清除 texture 槽与 shader；
- 可选保存到 `.tres` / `.res`，保存走确认门；
- 批量失败回滚，不让 live 材质停在半改状态。

不做：

- 材质导入参数（`.import` 侧车）、贴图导入设置；
- 材质预览/渲染状态、着色器编译校验；
- 材质子资源数组的按下标编辑；
- `resource.material.get/set/texture` 这类单步兼容工具；
- 把材质改动写进 `UndoRedo`（与 v1 的材质落盘语义一致，G17 明确返回 `undo_recorded=false`）。

## 2. 工具契约

机器可读来源：`specs/tools/material.toml`；生成物：`engine/modules/agent/register_tools.cpp`。

### 2.1 `material.query`

| 项 | 值 |
|---|---|
| capability / tier / thread | `resource.read` / T1 / main |
| 目标 | `path` 或 `handle` **恰好一个** |
| 可选参数 | `properties`（字符串数组）、`include_properties`（默认 true）、`include_shader_parameters`（默认 true） |
| 返回 | `handle`、`path`、`type`、`revision`、`handle_count`、`properties` |
| ShaderMaterial 额外 | `shader`（`path`/`type`，未设置时为 `null`）、`shader_parameters[]`（`name`/`type`/`hint`/`hint_string`/`value`） |
| 上限 | 属性与 shader 参数各 256 条，超出置 warning |

属性名支持三种写法：

1. 直接属性名，如 `albedo_color`；
2. 点号深层路径，如 `next_pass.roughness`；
3. `ShaderMaterial` 短 uniform 名，如 `tint`，内部映射到 `shader_parameter/tint`。

### 2.2 `material.mutate`

| 项 | 值 |
|---|---|
| capability / tier / thread | `resource.write` / T2 / main |
| 信封 | `dry_run=true`；不记录 Undo |
| `action` | `create` / `apply` |
| `create` | `type` 必填（可实例化 `Material` 子类）；可选 `shader`（仅 `ShaderMaterial`）、`properties`（对象）、`path`/`save_path`、`save`（默认 false）、`overwrite`（默认 false） |
| `apply` | 目标 `path`/`handle` 二选一；`operations` 必填，1..64 条 |
| `apply` 操作 | `set`（`property`/`value`）、`texture`（`property`/`texture` 路径，空串清除）、`shader`（仅 `ShaderMaterial`，路径或空串清除） |
| 返回 | `action`、`handle`、`path`、`type`、`applied`、`changed`、`changes[]`、`revision`、`saved`、`undo_recorded=false`；dry-run 额外 `would_apply`/`would_create`/`would_save` |
| 保存 | 只允许 `.tres` / `.res`；`save=true` 走动态确认门，确认请求为 `"material.mutate create save"` / `"material.mutate apply save"` |

## 3. 关键实现

### 3.1 影子材质整批校验

`apply` 先把目标 `duplicate(true)` 成影子材质，在影子上按顺序执行全部操作：

- 任一条失败，整批返回失败，live 材质一个字节都没动；
- `dry_run` 直接把影子的 `changes` 当预览返回；
- shader 操作可能改变后续 uniform 是否存在，影子预演保证顺序语义与真写一致。

### 3.2 journal 回滚

真写时每条成功操作先记录 `{target resource, leaf property, old value}`。中途失败按逆序恢复旧值，并在错误 `data` 里带 `rolled_back=true`。

保存失败也走同一条回滚路径：先恢复 live 值，再返回 `write_failed`，避免“文件没写成、内存已被改”。

### 3.3 深层路径与短 uniform 名

`find_property_path` 返回的是“叶子所属 `Resource` + 叶子 `PropertyInfo`”，实际 `set/get` 必须用 `info.name`，不能用完整点号路径。否则 `next_pass.roughness` 这类路径会找不到。这是 G17 实现期修掉的一个真实缺陷。

`ShaderMaterial` 的短名会先尝试直接属性；失败后再映射到 `shader_parameter/<name>`。`query` 与 `apply` 共用同一套解析。

### 3.4 句柄一致性与 overwrite

路径加载走 `ResourceStore::acquire`。同一路径已有租约时，`acquire` 返回旧 handle，但原实现仍把新 load 的 resource 当写目标，导致“改的是新副本、handle 指向旧副本”。现在 `load_material_path` 在 acquire 后重新 `store.resolve(handle)`，一律写 store 持有的 canonical 实例。

`create save` 到已租约路径时，使用 `store.handle_at_path` + `replace_resource` 复用并替换该 handle，避免文件已覆盖、内存里还是旧材质。

### 3.5 同路径保存与覆盖

- `create` 保存到已存在文件：必须 `overwrite=true`，否则 `precondition_failed`；
- `apply` 保存到当前同一路径：不要求 `overwrite`，但仍要求确认；
- `apply save_path` 指向其他已存在文件：必须 `overwrite=true`；
- 保存路径逃逸返回 `path_denied`；扩展名不是 `.tres/.res` 返回 `invalid_params`。

### 3.6 身份属性保护

显式拒绝修改 `resource_path` / `resource_scene_unique_id`。它们会破坏 `ResourceStore` 的路径索引与句柄映射，不属于“材质外观”。

### 3.7 外部桥动态确认

`material.mutate` 没有静态 `requires_confirmation`，首次调用返回 `confirmation_required` 并在 `data.confirm_token` 发一次性 token。

外部桥原先对 `confirm: true` 只调用 `request_confirmation()`，而该 API 要求静态确认声明，动态工具会二次失败。现在优先复用首次响应里的 `confirm_token`，没有再回退 `request_confirmation()`。G16 的静态确认工具行为不变。

## 4. 错误语义

| 错误码 | 触发 |
|---|---|
| `invalid_params` | 目标不是 Material、path/handle 同时给或都不给、参数类型错、属性不存在、只读/身份属性、操作不是对象、未知 op、空 operations、扩展名错 |
| `not_found` | 材质/纹理/shader 路径不存在或加载失败 |
| `stale_handle` | 句柄已 release |
| `path_denied` | 材质/纹理/shader/保存路径逃逸沙箱 |
| `too_large` | operations > 64，或查询属性 > 256 |
| `precondition_failed` | 保存目标已存在且未 `overwrite`；无保存路径 |
| `write_failed` | `ResourceSaver::save` 失败；返回 `rolled_back=true` |
| `confirmation_required` | `save=true` 未确认；`data.confirm_request` 标明动作 |
| `internal` | 影子材质无法复制、句柄无法替换等不应发生的状态 |

## 5. 真机验收

命令：

```powershell
cd E:\GitHub\我的项目\godot-agent-v2-wt
& 'D:\Dev\Python315\python.exe' tests\g17_material.py
```

结果：**112 passed, 0 failed**；原始日志 `%TEMP%\g17-material-11.out`。

构建：`platform=windows target=editor accesskit=no d3d12=no module_agenthost_enabled=no module_agent_enabled=yes -j6`，`%TEMP%\g17-build-7.log` 收尾为 `scons: done building targets.`（17.44 s）；同构建回归：

| 套件 | 结果 | 日志 |
|---|---|---|
| G1 `g1_smoke.py` | 83 / 0；默认 41 / 只读 18 / 写档 33 / 危险 41 | `%TEMP%\g17-reg-g1-smoke-2.out` |
| G2 `g2_smoke.py` | 103 / 0；`product_tool_count=39` | `%TEMP%\g17-reg-g2.out` |
| G3 `g3_smoke.py` | 187 / 0；编辑器写档 32 / 只读 18 / 危险 32 | `%TEMP%\g17-reg-g3.out` |
| G11 `g11_workflow.py` | 44 / 0；`tools.list` 39 | `%TEMP%\g17-reg-g11.out` |
| C6 `c6_game.py` | 3/3；只读 12 / 写档 17 / 危险 24 | `%TEMP%\g17-reg-c6-2.out` |
| G15 `g15_tilemap.py` | 113 / 0 | `%TEMP%\g17-reg-g15.out` |
| G16 `g16_audio.py` | 106 / 0 | `%TEMP%\g17-reg-g16.out` |

`tools/check.py`：`tool-contracts: OK (39 tools, 12 capabilities)`、`python syntax: OK (24 files)`。

### 5.1 断言覆盖

| 组 | 覆盖 |
|---|---|
| 工具可见性 | 39 工具、`material.query`/`material.mutate` 在场 |
| create | StandardMaterial3D、初始属性、handle、revision、不默认保存、不记 Undo |
| query | 同 handle、类型、颜色/粗糙度、revision、handle_count、省略 properties、单属性、shader 短名 |
| dry-run | `would_apply`、不改 live 颜色、不 bump revision、不记 Undo |
| 批量 apply | 三项 set、changes 数、revision 增长、颜色/粗糙度持久、`undo_recorded=false` |
| no-op | 同值不产生 change、不 bump revision（float 与 `real_t` 收敛后比较） |
| texture | 设置、descriptor 的 path/type、空串清除 |
| ShaderMaterial | create + shader、uniform 读取（tint/roughness/albedo_tex）、短名 query、float 与 sampler 批量写、清空 shader |
| create save | 未确认 `confirmation_required`、确认后落盘并重新加载、已存在拒绝、overwrite 复用 handle、dry save 不写、路径逃逸 |
| apply save | 同路径保存、save-as 新路径、已存在拒绝、扩展名错、路径逃逸、未确认不改 live |
| 失败回滚 | `write_failed`、`rolled_back=true`、live 值恢复 |
| 深层路径 | `next_pass` 句柄赋值 + `next_pass.roughness` 深层写入 |
| 负向参数 | 未知属性、身份属性、类型错误、缺失 texture/shader、StandardMaterial3D 上 shader op、非对象 operation、空/65 operations、257 properties、非字符串 property |
| 目标校验 | 非 Material 查询（`expected="Material"`、`got=<class>`）、缺失路径、路径逃逸、path/handle 互斥 |
| 生命周期 | `resource.release` 后 `stale_handle`；运行时文件不写回 fixture |

## 6. 已知边界

- `material.mutate` **不写 `UndoRedo`**，返回 `undo_recorded=false`；只保证单批失败 journal 回滚。
- 保存失败回滚只覆盖“已经进入 journal 的 live 改动”；`ResourceSaver::save` 自身写出的半成品由调用方按 `write_failed` 处理。
- texture/shader 通过路径加载后不单独在 `ResourceStore` 建句柄，返回的 descriptor 可能没有 handle；测试不强制要求。
- 不校验 shader 编译是否成功；只校验资源类型与路径。
- 不覆盖材质导入、贴图导入设置、预览渲染、材质子资源数组下标、材质播放/预览。
- 深层路径只支持属性链；数组下标（如 `materials/0`）不在 G17 范围。

## 7. 文件索引

| 文件 | 作用 |
|---|---|
| `engine/modules/agent/material/material_tools.h` | 工具声明 |
| `engine/modules/agent/material/material_tools.cpp` | query/create/apply、深层路径、shader 参数、texture、journal 回滚、保存确认 |
| `engine/modules/agent/SCsub` | 编译 `material/*.cpp` |
| `specs/tools/material.toml` | 契约单一来源 |
| `engine/modules/agent/register_tools.cpp` | 由 specs 生成，39 tools |
| `engine/modules/agent/resource/resource_store.h/.cpp` | `handle_at_path`、`replace_resource`、路径句柄一致性 |
| `engine/modules/agent/external/external_server.cpp` | 动态确认 token 复用 |
| `tests/g17_material.py` | 112 项真机驱动 |
| `tests/fixtures/g17-project/` | `project.godot`、`g17_test.gdshader`、两张 `GradientTexture2D` |
| `tools/package.py` | 阈值 >=39，收入 docs/22、material 源文件/契约/测试/夹具 |

## 8. 复现与回归

```powershell
# 构建前先杀残留进程
Get-Process godot.windows.editor* -ErrorAction SilentlyContinue | Stop-Process -Force

cd D:\godot-master\godot-master
$env:PYTHONPATH="$env:TEMP\scons_pkg"
& D:\Dev\Python315\python.exe -c "import sys; from SCons.Script import main; sys.exit(main())" `
  platform=windows target=editor accesskit=no d3d12=no module_agenthost_enabled=no module_agent_enabled=yes -j6

cd E:\GitHub\我的项目\godot-agent-v2-wt
& 'D:\Dev\Python315\python.exe' tests\g17_material.py
python tools\check.py
```

发布包已在 G17 提交后构建：`dist/godot-agent-v2-15fe847fc182.zip`，75,145,623 bytes，SHA-256 `FC0930DFCCDD428E0EC00285BB07522BEC7E013AF6041B05338243E324C536D6`；`--check --with-exe` 11 项 PASS（39 工具）；包内 G17 112、G16 106、G15 113、G14 66 均 0 失败。G16 包（37 工具）不能当 G17 交付。
