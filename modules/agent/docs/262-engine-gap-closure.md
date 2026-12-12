# 262 — 引擎工具缺口收口：TileSet、SpriteFrames、语义索引、剖析、录制、WebSocket/UPNP

> 接 [260](260-real-model-and-tool-audit.md) 的 8 项缺口审计和 [261](261-asset-dependencies-and-touch.md) 的“先扩已有入口”。
> 本轮把引擎主路径能验收的 6 项做完；C#/GDExtension 构建链已在 [263](263-csharp-gdextension-build.md) 接进 `engine.build`，MCP 适配仍按外部/侧车边界处理。
> 工具面 **121 → 122**，只新增一个 `sprite_frames.mutate`；其余全部扩已有工具，不制造重复入口。

## 1. TileSet 深度编辑（扩 `tileset.mutate`）

### 1.1 补齐的操作

原来的 `tileset.mutate` 只能建图集、加 tile、改纹理区域。现在补到 TileSet 的完整作者化层：

- 层：`add_occlusion_layer` / `set_occlusion_layer` / `remove_occlusion_layer`；
- 物理：`add_physics_layer` / `set_physics_layer` / `remove_physics_layer`；
- 导航：`add_navigation_layer` / `set_navigation_layer` / `remove_navigation_layer`；
- 地形：`add_terrain_set` / `set_terrain_set` / `remove_terrain_set`；
- 地形项：`add_terrain` / `set_terrain` / `remove_terrain`；
- 自定义数据：`add_custom_data_layer` / `set_custom_data_layer` / `remove_custom_data_layer`；
- 替代 tile：`add_alternative` / `remove_alternative`；
- 单 tile 绑定：`set_tile_terrain`、`set_tile_physics`、`set_tile_navigation`、`set_tile_occlusion`、`set_tile_animation`、`set_tile_custom_data`。

`set_tile_physics` 支持 collision polygon、one-way、one-way margin、constant linear/angular velocity；`set_tile_navigation` 创建 `NavigationPolygon` 并 `make_polygons_from_outlines()`；`set_tile_occlusion` 创建 `OccluderPolygon2D`；`set_tile_animation` 支持 columns、separation、speed、mode、帧数或 durations。

### 1.2 回读

`tileset.mutate` 保存后直接返回 `tile_set` 摘要，`tilemap.query` 也返回同一份摘要：

- `occlusion_layers`、`physics_layers`、`navigation_layers`；
- `terrain_sets`（含每个 terrain 的 name/color）；
- `custom_data_layers`；
- 每个 atlas tile 的 `alternative_count` / `alternatives`。

不再需要“写完再开一次场景”才能确认层和地形是否真的落盘。

### 1.3 边界

- 仍不负责导入图集纹理；纹理必须先由 `resource.import` 或项目导入流程生成。
- 物理/导航/遮挡 polygon 用点数组传入，不做可视化编辑。
- 删除层用 `-1` 缺省时引擎只报错、不返回结构化 `invalid_params`；调用方应显式给 `layer`。

## 2. SpriteFrames 与 AnimatedSprite2D（新 `sprite_frames.mutate`）

### 2.1 入口

```text
sprite_frames.mutate(
  path="res://art/player_frames.tres",
  operations=[
    {"op": "create"},
    {"op": "add_animation", "animation": "idle", "fps": 8, "loop": "linear"},
    {"op": "add_frame", "animation": "idle", "texture": "res://art/idle_0.png"},
    {"op": "add_frame", "animation": "idle", "texture": "res://art/idle_1.png", "duration": 0.2}
  ],
  save=true
)
```

支持：

- `create`、`add_animation`、`remove_animation`、`rename_animation`；
- `set_animation`（FPS、loop）、`add_frame`、`set_frame`、`remove_frame`；
- `clear_animation`、`clear_all`；
- 循环模式接受 `none/linear/pingpong` 或 `0..2`；
- 帧可带 `duration`，不传则用资源默认帧时长；
- `node` 可绑定当前编辑场景里的 `AnimatedSprite2D`，并可同时指定 `animation`；`dry_run` 不改节点。

返回 `sprite_frames` 摘要：动画数、每个动画的 `speed`/`loop`/`frame_count`/`frames`。

### 2.2 岗位归属

只进 `exclusive.animation`，owner 是 `animation` 岗位。`animation` 岗位从 29 个工具变为 30 个；不把资源作者化工具塞给 UI、tech-art 等岗位，避免每个子代理都背一份完整 schema。

## 3. GDScript 语义导航（扩 `workspace.symbols`）

`workspace.symbols` 从“列声明”扩成位置查询：

```text
workspace.symbols(action="hover", path="res://scripts/actor.gd", line=12, column=8)
workspace.symbols(action="definition", ...)
workspace.symbols(action="references", ..., scope="project")
workspace.symbols(action="completion", ...)
```

- `query` 是原行为，按名字/kind 搜声明。
- `hover` 返回 `token`、`kind`、`preview`、`container`，能区分局部变量、成员、函数、内建符号。
- `definition` 返回声明位置（`path`/`line`/`column`）。
- `references` 支持 `scope=file|project`，返回 `count` 和每处位置，并标记声明点。
- `completion` 按光标前缀返回候选，包含当前作用域可见的局部符号。

文本扫描前先屏蔽注释和字符串字面量，所以 `references` 不会把文档句子里的同名单词算成代码引用。实现复用现有 AST 声明索引和 staged overlay，不引入 LSP 进程。

边界：这是声明级语义，不是完整类型推导；跨脚本的成员类型、泛型、lambda 捕获不做类型检查。需要编译器级诊断仍走 `script.check` / `diagnostics`。

## 4. 逐帧采样与 GDScript 函数剖析（扩 `runtime.stats`）

两条数据链合在一个入口：

- `runtime.stats frames=N`：逐帧采样 FPS、process/physics 时间等指标，返回 `samples`、`metrics.avg/min/max/last`；
- `runtime.stats action=script_start|script_stop|script`：调用 `ScriptServer` 各语言的 `profiling_start/stop/get_accumulated_data`，返回按 `self_time` 降序的函数行。

函数行字段：

```json
{
  "language": "GDScript",
  "signature": "tick",
  "call_count": 120,
  "total_time_us": 3200,
  "self_time_us": 1800,
  "internal_time_us": 1200,
  "total_time_ms": 3.2,
  "self_time_ms": 1.8
}
```

同时返回 `active`、`started_at_ms`、`elapsed_ms`、`function_count`、`languages_with_data`、`truncated`。单语言最多 8192 行，超出置 `truncated=true`。

边界：这是函数级累计剖析，不是逐帧调用树；要看某一帧的毛刺，先用 `frames=N` 锁定帧，再在复现窗口内开关 `script_start/script_stop`。

## 5. MovieWriter 游戏内录制（扩 `runtime.run`）

### 5.1 入口

```text
runtime.run(
  action="start",
  scene="res://main.tscn",
  record_path="user://agent_recordings/run.avi",
  record_fps=30
)
```

- `record_path` 支持 `res://`、`user://`、绝对路径；相对路径自动补 `res://`。
- 扩展名只接受 `.avi` 和 `.png`；`.png` 走 PNG 帧序列 + WAV。
- `record_fps` 可选，1..240；给了就同时加 `--fixed-fps`，不给则用引擎默认。
- 目录不存在会递归创建。
- `runtime.run action=query` 会返回 `recording`：`path`、`absolute_path`、`fps`、`exists`、`bytes`，PNG 模式还有 `frame_count`。

### 5.2 无头保护

MovieWriter 在 dummy renderer 上会崩在 `RendererDummy::TextureStorage::texture_2d_get`。因此编辑器本身是 `--headless` 时，带 `record_path` 的启动直接返回：

```json
{"code": "precondition_failed", "message": "record_path needs a rendering display; the editor is running headless"}
```

录制验收必须在有渲染显示的编辑器里跑；无头只跑逻辑/工具回归。

## 6. WebSocket 与 UPNP（扩 `runtime.multiplayer`）

### 6.1 WebSocket 传输

`runtime.multiplayer` 新增 `transport`：

- `transport="enet"`：原行为，`host` 用 `port/max_clients`，`join` 用 `address/port`。
- `transport="websocket"`：`host` 用 `port/bind_address`，`join` 用 `url`；`url` 省略时拼 `ws://address:port`。
- `state` 返回 `peer_class` 和 `transport`，可直接确认当前是 `WebSocketMultiplayerPeer` 还是 `ENetMultiplayerPeer`。
- 未知 transport 返回 `invalid_params`；WebSocket URL 不以 `ws://`/`wss://` 开头也拒绝。

### 6.2 UPNP

```text
runtime.multiplayer(action="upnp", upnp_action="status")
runtime.multiplayer(action="upnp", upnp_action="map", port=9000, protocol="UDP")
runtime.multiplayer(action="upnp", upnp_action="unmap", port=9000, protocol="UDP")
```

- `discover` 在游戏侧 `WorkerThreadPool` 后台执行并立即返回（`blocking=false`），结果用 `discover_status` 轮询：`task_started` 表示任务已启动，`discover_state` 为 `running`/`done`，`done` 时带 `discover_result`、`device_count`、`gateway_found`。`UPNP::discover` 按网卡逐个扫描且不接受墙钟预算（miniupnpc 的 delay 是每网卡毫秒），同步执行会冻结游戏数秒到数十秒，所以放到后台任务，完成后把已填充的 UPNP 实例交给游戏主线程。
- `status` 读当前实例，返回 `discovered`、`device_count`、`gateway_found`，有网关时带 `gateway_control_url`/`gateway_local_address`/`gateway_status`。
- `map` 需要表中已有网关，否则返回 `upnp_unavailable` 并提示先 `discover` 再 `discover_status`。
- `unmap` 调 `delete_port_mapping(port, protocol)`，返回 `mapping_result`/`unmapped`。
- `query_external_address` 默认关闭；打开才查外网地址，避免路由器的 HTTP 查询把工具调用拖过超时。

边界：没有 IGD 的网络只能验证 `status` 的“无网关”路径；`map/unmap` 需要真实路由器配合，测试环境不擅自改本机端口映射。

## 7. 验收

| 测试 | 结果 | 说明 |
| --- | --- | --- |
| Windows editor 构建 | exit 0 | 增量构建，0 错误 |
| `tests/g76_tools.py` | **196 / 0** | TileSet 深层层/地形/自定义数据/alternative 回读、SpriteFrames 创建/编辑/绑定、`workspace.symbols` hover/definition/references/completion、逐帧 + 脚本剖析 |
| `tests/g15_tilemap.py` | **113 / 0** | TileMap/TileSet 既有路径未回归 |
| `tests/g64_fourteen_capabilities.py` | **53 / 0** | 能力位与既有工具未回归 |
| `tests/g168_tool_gaps.py` | **63 / 0** | 工具缺口与岗位工具范围未回归 |
| `tests/g264_movie_writer.py` | **8 / 0** | 扩展名拒绝、录制启动、fps、停止后文件存在、RIFF AVI 头 |
| `tests/g265_multiplayer_transport.py` | **13 / 0** | WebSocket host/join、服务端看到客户端、transport 回读、未知 transport 拒绝、UPNP status |
| `tools/check.py` | OK | 122 tools / 12 capabilities；23 岗位、122 可达、57 包（51 共享 / 6 专属）；187 个 Python 文件语法 OK |
| `tests/real_model_e2e.py --team` | **1/1 PASS** | 本机网关 `auto/deepseek-v4.1-flash`；父代理派工、designer 子代理读 `project.godot`、7 个基础用例全 PASS |

证据：

- [build.txt](evidence/g263/build.txt)
- [g76.txt](evidence/g263/g76.txt)
- [g15.txt](evidence/g263/g15.txt)
- [g64.txt](evidence/g263/g64.txt)
- [g168.txt](evidence/g263/g168.txt)
- [g264.txt](evidence/g263/g264.txt)
- [g265.txt](evidence/g263/g265.txt)
- [check.txt](evidence/g263/check.txt)
- [real-model.txt](evidence/g263/real-model.txt)

真实模型回归暴露了一个提示词边界：主代理原先无条件要求“有工程改动先派岗位”，但 `rotate_box` 用例没有 `team_policy.json`，模型因此拒绝执行一次合法的 `editor_view rotate`。已改成按 `team_policy_loaded` 分支：有团队策略才派工，没有策略时按当前权限直接写并回读。复跑 `--team` 1/1 PASS。

## 8. 边界与未做

- **C#/GDExtension 构建链**：已接进 `engine.build` 的 `action=detect` 与 `pipeline=dotnet|gdextension`，见 [263](263-csharp-gdextension-build.md)；不再要求手写 `.agent/engine.json`。
- **MCP 适配**：仍是独立可选侧车，不替换原生 C++ 进程内工具层。
- **WebRTC**：本轮只做 WebSocket + UPNP；WebRTC 需要信令/STUN/TURN 与 SDP 交换，不能用一个 `transport` 枚举草率收口。
- **UPNP 映射实测**：当前环境没有可用的 IGD，`map/unmap` 只完成代码路径和结构化错误，未做真实路由器改配置验收。
- **录制的音频**：AVI 当前带的是 MovieWriter 默认音频轨（dummy 驱动下为静音）；要验证项目音频，需要非 dummy 音频驱动和目标平台解码。
