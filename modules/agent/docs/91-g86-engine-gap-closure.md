# G86：补齐四类引擎操控缺口

> 接 [90-g85-engine-coverage-audit.md](90-g85-engine-coverage-audit.md)。G85 按“语义工具 +
> 通用导轨 + 窄口”审计出 6 类硬缺口；G86 把其中 4 类做成可验收的产品能力，没有增加
> 产品工具数，而是扩展既有工具的参数/动作。
> 工具面保持 **106 个 / 12 个能力位 / 23 个 T3**（G86 时点快照；G87 已扩到 108，见 `docs/92-g87-image-mesh.md`）。

## 1. 本轮关闭的缺口

| # | G85 缺口 | G86 入口 | 关键边界 |
|---|---|---|---|
| 1 | 运行中增删/重挂场景节点 | `runtime.object action=add\|remove\|reparent` | 只允许可实例化 `Node` 子类；拒绝 `SceneTree/MainLoop/Window/Viewport/SubViewport`；`remove`/`reparent` 走确认门；当前场景根和 `/root` 不可删/重挂 |
| 2 | 二进制资产原样读写 | `workspace.read mode=bytes`；`workspace.batch action=write` | base64 + SHA-256；单次读 4 MiB（可分块）、写上限 16 MiB；`write` 走确认门、临时文件 rename、拒绝覆盖除非 `overwrite=true` |
| 3 | `EditorSettings` | `engine.settings scope=editor` | 仅编辑器进程；`get/list/set`；`set` 走确认门，`save=false` 只改内存；不把 `EditorSettings` 单例暴露给模型 |
| 5 | 进程级单例只读信息 | `runtime.stats` 的 `system/display/audio/rendering` | 只读；不开放 `OS/DisplayServer/RenderingServer/AudioServer` 原始单例 |

## 2. `runtime.object` 生命周期动作

新增三个动作，仍然走同一个实时对象表与句柄：

```text
runtime.object(run_id, action=add, parent="/root/G4Game", type="Node2D",
               name="Enemy", properties={...})
runtime.object(run_id, action=reparent, path="/root/G4Game/Enemy",
               parent="/root/G4Game/Enemies", keep_global_transform=true)
runtime.object(run_id, action=remove, path="/root/G4Game/Enemy")
```

- `add`：先校验类名、可实例化、`Node` 继承链与阻断类，再校验 `properties`；实例化后
  `set_name` / 属性写入，`add_child`，返回实际 `path`、`name`、`handle`。`dry_run` 只做类与
  属性校验，不创建节点。
- `remove`：默认 `queue_free()`，返回 `queued_free=true`；如果节点在会话对象表里有句柄，
  同时释放该句柄。`/root` 和各场景当前根节点拒绝删除，避免把运行中的场景生命周期拆掉。
- `reparent`：拒绝自身/后代作为新父节点，拒绝 `/root` 与当前场景根；`keep_global_transform`
  默认 `true`。返回 `path` 与 `new_path`。
- 仍然禁止通过 `runtime.object action=call` 调 `add_child` / `remove_child` / `reparent` /
  `queue_free` / `free` / `change_scene_to_file`；生命周期只能走上述显式动作，避免任意方法透传。
- `remove` / `reparent` 在工具层需要确认；`add` 不要求逐次确认，因为新节点默认不挂脚本、
  可由后续 `remove` 回收，适合生成敌人/掉落物/UI 这类高频操作。

实现：`game_object_service.cpp` 的 `_add()` / `_remove()` / `_reparent()`，`runtime_manager.cpp`
的参数透传与确认门，`specs/tools/runtime.toml` 的 `parent/type/name/keep_global_transform`。

## 3. 二进制资产

### 读

`workspace.read(mode="bytes", path="icon.png")` 返回：

```json
{
  "path": "icon.png",
  "mode": "bytes",
  "encoding": "base64",
  "base64": "...",
  "offset": 0,
  "next_offset": 12345,
  "truncated": false,
  "bytes": 12345,
  "returned_bytes": 12345,
  "sha256": "..."
}
```

- 不经过 UTF-8 解码，不会破坏 PNG/WAV/GLB；
- 单次最多 4 MiB（`max_bytes`），大文件按 `offset` 分块读，返回 `truncated` 与 `next_offset`；
- `offset` 按字节；`sha256` 对本次返回的块计算，`sha256_scope=file|chunk` 标明是否整文件。

### 写

`workspace.batch` 增加 `action="write"`：

```json
{"operations": [{
  "action": "write",
  "to": "assets/generated/icon.png",
  "data_base64": "...",
  "overwrite": true,
  "create_dirs": true
}]}
```

- 与 `copy/move/delete/mkdir` 共用批量确认门、`dry_run` 与逐项错误；
- base64 会重新编码比对，非法输入回 `invalid_params`；
- 写入临时文件再 rename，失败清理临时文件；`overwrite=false` 时目标存在直接拒绝；
- 返回 `bytes` 与 `sha256`，便于调用方回读核对。

## 4. `EditorSettings`

`engine.settings` 增加 `scope`，默认 `project`（原行为不变）：

```text
engine.settings(action="list", scope="editor", prefix="interface/editor")
engine.settings(action="get", scope="editor", key="interface/editor/...")
engine.settings(action="set", scope="editor", key="...", value="...", value_type="string", save=false)
```

- 仅编辑器进程可用；非编辑器或非 `TOOLS_ENABLED` 构建返回 `unsupported`；
- `set` 仍走 `confirmation_required`，`readback` 回读实际值；
- `save=false` 只改内存，便于临时调整主题/语言/外部编辑器再恢复；`save=true` 调
  `EditorSettings::save()`；
- 不暴露 `EditorSettings` 对象本身，仍然只能按键读写。

## 5. 运行中系统信息

`runtime.stats` 增加四个只读块：

- `system`：OS 名称/版本、locale、CPU 数、运行毫秒、是否 headless；
- `display`：DisplayServer 名称、屏幕数、主屏、屏幕/窗口尺寸、窗口模式；
- `audio`：驱动名、输出设备、mix rate、speaker mode、输出延迟；
- `rendering`：当前渲染驱动/方法、显卡 adapter/vendor/API 版本。

这些字段不改变 `runtime.stats` 的 T1 / `runtime.read` 级别，也不开放原始服务器单例。
窗口写操作（标题/模式/大小）不另开工具：`runtime.object action=attach path="/root"` 后，
可对根 `Window` 做 `get/set/call`（`title`、`mode`、`size`、`position` 等），
`set/call` 仍走确认门；headless 下部分写操作无视觉效果。G66 工具层已用标题写入与回读验证。

## 6. 验收

构建：editor `%TEMP%\g86-build-4.log` EXIT=0（19.73 s，增量；含二进制分块读第二次构建）。

| 测试 | 结果 | 新增覆盖 |
|---|---|---|
| `tests/g4_smoke.py` | **37 / 0** | 原场景控制回归 |
| `tests/g66_runtime_objects.py` | **72 / 0** | add dry-run/live、reparent、remove、根节点保护、树回读 |
| `tests/g66_tool_layer.py` | **39 / 0** | 工具层 add、reparent/remove 确认门、节点离树、根 Window 写标题、system/display/audio/rendering |
| `tests/g82_fast_read.py` | **39 / 0** | bytes 读写、base64/SHA-256、批量写确认门、EditorSettings list/get/set |
| `tests/g36_engine_settings.py` | **27 / 0** | `scope=project` 原行为回归 |
| `tests/g64_fourteen_capabilities.py` | **53 / 0** | 106 工具 / 能力位回归 |
| `tests/g65_unified_object.py` | **75 / 0** | 统一对象层回归 |
| `tests/g76_tools.py` | **167 / 0** | 广域工具回归 |
| `tests/g80_network.py` | **21 / 0** | 网络/XR 回归 |
| `tools/check.py` | OK | **106 tools / 12 capabilities / 95 Python files** |

## 7. 还剩什么

- **Image/Texture 像素、ArrayMesh 表面、Skeleton、Lightmap/VoxelGI 烘焙**：G87 已补 Image/ArrayMesh（`image.mutate` / `mesh.mutate`，见 `docs/92`）；Skeleton、Lightmap/VoxelGI 烘焙仍没有专用语义
  工具。通用 `engine.object`/`engine.call` 能覆盖一部分构造与属性，但复杂数组、骨骼层级和
  异步烘焙仍应做成 `image.mutate` / `mesh.mutate` 这类资源域工具，或以项目脚本封装。
- **游戏内任意脚本**：仍不开放。`script.run` 只在编辑器沙箱；游戏侧推荐 `runtime.command`
  注册命令，或把逻辑写进项目脚本后由 `runtime.object call` 调用。把任意 GDScript 执行器
  暴露给模型，等于把游戏进程变成远程代码执行面，不作为默认能力。
- **窗口写操作**：`runtime.stats` 只读窗口信息；标题/模式/大小写操作尚未开放。

结论：按“主要工作流 + 通用导轨 + 窄口”的口径，G86 后 6 类硬缺口已关闭 4 类；G87 再关闭 Image/ArrayMesh，剩余 Skeleton、Lightmap/VoxelGI 烘焙与游戏内脚本等仍需专门的产品边界，而不是继续加一个泛化反射工具。
