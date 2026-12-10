# G80：网络/XR 语义、真实导出、导航时序与外部桥性能

> 状态：已完成。工具面 **105 个 / 12 个能力位**（T1 38 / T2 45 / T3 22）。
> **G81 已补上带 agent 的模板与导出游戏外部桥，见 [87-g81-bridge-export.md](87-g81-bridge-export.md)；
> 本文“导出游戏不含 agent”是 G80 当时的状态。**
> 构建 `%TEMP%\g80-build-20.log` EXIT=0。真机结果：G76 **167/0**
> （`%TEMP%\g80-reg-g76-final.log`）、G80 网络/XR **21/0**（`g80-network-final2.log`）、
> 真实导出 **11/0**（`g80-export-final.log`）、官方外部基准 **G7_BENCH=PASS**，
> `tools/list` p50 **1.44 ms**（`g80-b1-final4.log`）。

## 1. 本轮补了什么

| G79 留下的口子 | G80 的入口 | 边界 |
|---|---|---|
| 多人网络只有只读统计 | `runtime.multiplayer`：`state` / `host` / `join` / `close` / `rpc` | 只对当前 `SceneTree` 的 `MultiplayerAPI` 操作；`rpc` 走 `Node::rpcp`，最多 16 个参数，`target=0` 广播、`target=1` 发给服务器 |
| XR 只有只读统计 | `runtime.xr`：`state` / `initialize` / `uninitialize` / `set_world_scale` | 无 XR 接口时明确返回 `unsupported`；世界缩放按 `XRServer` 真实值写回读 |
| `export.run` 只能报 `export_unavailable` | 真实 Windows 导出：`export.preset` 支持 `options`，`export.run` 调平台导出并检查产物存在 | 导出本身不是 dry-run；当前模板用 `module_agent_enabled=no`，导出游戏**不携带 agent 模块** |
| 2D 导航绕序错误 + 异步 iteration 竞态 | 修 fixture 绕序；3D/2D 路径查询等待 region 的异步 iteration 完成 | 只在路径为空时等，最多 64 × 1 ms；map iteration 已变化仍为空即按“无路”返回 |
| 外部桥单条 `tools/list` 被主线程帧率锁在 ~7 ms | 工具/快照缓存 + `tools/list` IO 线程快路径 + 部分写立即续写 | 快路径只服务不可变工具快照；授权、队列、在途请求、generation、待发响应数五道门，任一门不满足回主线程 |

## 2. 多人网络与 XR

### 2.1 端点

`runtime.multiplayer`：

- `action=state`：`available`、`has_peer`、`unique_id`、`is_server`、`peer_count`、`peers`、
  `is_offline`、`server_relay`、`root_path`。
- `action=host`：`port`（1024..65535）、`max_clients`（1..64）、`server_relay`；动态
  `ClassDB::instantiate("ENetMultiplayerPeer")`，`create_server` 后挂到
  `SceneTree::get_multiplayer()->set_multiplayer_peer()`，返回 `unique_id`。
- `action=join`：`address`、`port`；`create_client` 后挂 peer，返回 `unique_id`。
- `action=close`：清空 peer；只关闭非 `OfflineMultiplayerPeer` 的真实 peer。
- `action=rpc`：`node`（逻辑路径 `/root/...`）、`method`、`args`（最多 16 个）、
  `target`（0 广播、1 服务器）、`reliable`；走 `Node::rpcp`，返回 `sent`、`target`、
  `method`、`arg_count`。

`runtime.xr`：

- `action=state`：`available`、`initialized`、`interface_count`、`primary_interface`、
  `tracker_count`、`world_scale`、`interfaces[]`（name/id/capabilities）。
- `action=initialize`：调 `XRServer::initialize()`，回读 `initialized`。
- `action=uninitialize`：调 `XRServer::uninitialize()`，回读 `initialized`。
- `action=set_world_scale`：只接受有限正数，写入后回读。

### 2.2 踩到的两个真机问题

1. **Godot 默认挂的是 `OfflineMultiplayerPeer`**，`has_multiplayer_peer()` 恒为 true。
   早期代码按“已有 peer 就拒绝 host/join”写，导致测试第一次 host 失败。
   现在只有现有 peer **不是** `OfflineMultiplayerPeer` 时才拒绝；`state.has_peer`
   对 Offline peer 报 false；`close` 也不去关 Offline peer。
2. **测试的 `free_port()` 用 TCP 探端口，ENet 用 UDP**。第一次复跑报
   `create_server failed: Can't create`，改为 `SOCK_DGRAM` 后稳定。

### 2.3 验收

`tests/g80_network.py` 起两个 `runtime.run` 进程：

- host 进程建 ENet 服务器，join 进程连上，双方 `state` 都看到 peer；
- 客户端向 `node=/root/NetworkMain` 的 `echo` 发 `target=1` 真实 RPC；
- 服务器回读 `rpc_value` 与 `rpc_count`，确认 payload 到达且只执行一次；
- 关闭 peer 后 `state.has_peer=false`；
- XR 在无接口的无头环境走 `state`/`set_world_scale`/`initialize`/`uninitialize`，
  全部返回确定结果，不把“没有头显”当成工具失败。

结果：**21 passed / 0 failed**（`%TEMP%\g80-network-7.log`）。

## 3. 真实导出

### 3.1 实现

- `export.preset` 新增 `options` 字典，透传给 `EditorExportPreset`；
- `export.run` 调 `preset->get_platform()->export_project(preset, output, ...)`，
  完成后 `FileAccess::exists(output)`，不存在回 `export_failed`；
- 测试 preset 显式设置 `debug/export_console_wrapper=1`、`binary_format/embed_pck=False`，
  产物是 `game.exe` + `game.pck` + `game.console.exe`。

### 3.2 模板

本机模板构建：

```powershell
cd D:\godot-master\godot-master
$env:PYTHONPATH="$env:TEMP\scons_pkg"
& D:\Dev\Python315\python.exe -c "import sys; from SCons.Script import main; sys.exit(main())" `
  platform=windows target=template_debug module_agent_enabled=no accesskit=no d3d12=no -j6
```

产物 `D:\godot-master\godot-master\bin\godot.windows.template_debug.x86_64.exe`
（77,617,152 bytes）。**带 agent 的模板仍链接失败**：32 个未解析符号集中在
`audio_playback.cpp`、`world_tools.cpp`（`tool_navigation_bake`）与
`project_tools.cpp`（`EditorExport*`），都是 editor-only 引用。因此本轮明确：
**导出游戏可运行，但不含 agent 模块**；agent 的权限、撤销栈、编辑器面板本来就
属于编辑器进程，不把 editor-only 工具硬塞进模板。

### 3.3 验收

`tests/g80_export.py`：

- 在 `Path.home()` 下建临时根目录（继承正常 ACL），不用 `tempfile.mkdtemp()` 的 `%TEMP%`；
- 创建 Windows Desktop preset，dry-run 看到 runnable preset；
- 真导出后检查 `game.exe`、`game.pck`、`game.console.exe` 存在且非空；
- 用 `game.console.exe --headless` 启动，stdout 必须含 `EXPORTED_GAME_OK`。

结果：**11 passed / 0 failed**（`%TEMP%\g80-export-7.log`），保留目录
`C:\Users\MSUser\g80-export-z6s_nm_t`（`game.exe` 77,476,352 bytes、
`game.console.exe` 161,792 bytes、`game.pck` 2,088 bytes）。

### 3.4 `%TEMP%` 的假失败

同一模板 + 同一 pck 放到 `C:\g80t`、`Documents`、`Roaming`、`Path.home()` 都能跑；
只在 `%TEMP%` 下报 `Couldn't load project data ... Is the .pck file missing?`。
`%TEMP%` 的 ACL 只有 AppContainer SID 的 Modify 权限，没有 `Users` / `Authenticated Users`，
从该目录启动的进程读不到同目录 pck；console wrapper 找不到主 exe 也是同一原因。
**不要再把“导出失败”归因到 pck 格式或 Godot 导出逻辑。**

## 4. 2D/3D 导航时序

### 4.1 两个独立问题

1. **绕序**：`main2d.tscn` 原来的 `polygons = [PackedInt32Array(0, 1, 2, 3)]` 是逆时针，
   Godot `NavigationPolygon` 需要顺时针。临时 `nav_probe.gd` 确认
   `cw_current=false`、`cw_reversed=true`；改为 `(0, 3, 2, 1)` 后首次通过。
2. **异步 iteration 竞态**：绕序修好后仍会偶发 `iteration=0` / `path=[]`。
   `map_force_update()` 里的 `map->sync()` 只在 WorkerThreadPool 任务**已完成**时消费；
   任务还在跑就直接 `map_get_path()`，map iteration 仍是旧值，路径为空。

### 4.2 修复

- 3D 与 2D 路径查询都改成有界等待：

```text
initial_iteration = map_get_iteration_id(map)
for attempt in 0..63 while path.is_empty():
    delay_usec(1000)
    map_force_update(map)
    path = map_get_path(...)
    if path.is_empty() and map_get_iteration_id(map) != initial_iteration:
        break   # 地图已经重建过，仍无路 = 真的无路
```

- 不再用“翻转 region.enabled 再恢复”的标脏法作为唯一手段；那只能触发重建，
  不能保证 worker 任务在本次调用内完成。
- 诊断字段保留 `map_active`、`map_regions`、`iteration`。

### 4.3 验收

`tests/g76_tools.py` 在 `g80-build-13` 上连续两次 **167 passed / 0 failed**
（`%TEMP%\g80-reg-g76h1.log`、`g80-reg-g76h2.log`）。覆盖：

- 3D 初始 region 查询、bake 后路径与到达；
- 2D `scene.open` 后首查路径与到达；
- 2D/3D 物理射线、TileSet/MeshLibrary、workspace tree/batch、runtime stats 等。

修复前的两个反例保留在日志里：`g80-reg-g76e.log`（2D `iteration=0`）与
`g80-reg-g76g.log`（3D bake 后 `iteration=2`、path 空），用于说明“只翻转 enabled”
不足以保证时序。

## 5. 外部桥性能

### 5.1 三轮优化

| 轮次 | 改动 | 目的 |
|---|---|---|
| 1 | `AgentHost` 缓存每个 session 的工具数组与默认 session 的 `tools` JSON；tier/session 变化时失效 | 消除每次 `tools/list` 重建 105 个 tool dict |
| 2 | `ExternalServer` 缓存 MCP 形状的 `tools/list` result JSON；`agent/snapshot` 复用缓存 tools JSON，手工拼 `capabilities` 与 `tools` 两个数组 | 消除 39 KB / 139 KB 响应的重复 stringify |
| 3 | `tools/list` 的 IO 线程快路径：主线程把完整 result JSON 发布为不可变快照，IO 线程在授权、队列空、无主线程在途请求、generation 一致时直接拼 `id` 回包；另修部分写成功后仍空等 500 µs 的问题 | 让唯一幂等只读的发现方法绕过主线程帧调度 |

快路径的并发边界：

- 只有 `authorized_flag` 为真才走；新连接在 accept 时重置为 `token.is_empty()`，重连不会继承上一个连接的授权。
- `requests` 为空且 `main_inflight == 0` 才走，避免 `tools/list` 越过仍在队列或执行中的 `initialize` / `tools/call`。
- 快照带 `AgentHost` 的工具缓存 generation；tier/session 变化后 generation 不匹配，自动回落到主线程重建。
- IO 线程待发响应超过 32 条时不再走快路径，防止绕过主队列上限后无限堆积。
- 复制快照后再查一次 generation；即使极端竞态下返回了旧发现列表，`tools/call` 仍按当前 tier 拒绝不可见工具。

### 5.2 数据

基线（旧构建、105 tools）：

| 方法 | p50 µs | p95 µs | dispatch µs | serialize µs | bytes |
|---|---:|---:|---:|---:|---:|
| `tools/list` | 7004.9 | 9254.5 | 2946.8 | 938.9 | 39,408 |
| `agent/snapshot` | 12089.5 | 15394.4 | 5122.4 | 3800.1 | 139,529 |
| `workspace.read` | 6994.0 | — | 482.9 | 31.1 | 500 |

第 1–2 轮后（`benchmarks/g80-final.json`，500/250/250 次）：

| 方法 | p50 µs | p95 µs | dispatch µs/次 | serialize µs/次 | bytes |
|---|---:|---:|---:|---:|---:|
| `tools/list` | 6971.1 | 7551.1 | 39.5 | 29.9 | 39,408 |
| `agent/snapshot` | 6965.6 | 8013.8 | 153.5 | 98.8 | 139,526 |
| `workspace.read` | 6989.1 | 7824.2 | 522.4（统计噪声） | 35.9 | 500 |

第 3 轮后官方 `benchmarks/b1_external.py --calls 200`（`benchmarks/g80-final-fast.json`，
`%TEMP%\g80-b1-final4.log`）：

| 方法 | p50 µs | p95 µs | max µs | 相对基线 p50 |
|---|---:|---:|---:|---:|
| `tools/list` | 1439.5 | 2215.9 | 24494.1 | **4.9×**（多次运行 1.44–1.89 ms） |
| `agent/snapshot` | 6967.4 | 8193.1 | 10138.1 | 1.0×（仍受帧调度） |
| `workspace.read` | 6982.3 | 7969.3 | 9136.6 | 1.0×（仍受帧调度） |

`G7_BENCH=PASS`（门限 p95 ≤ 100000 µs）。

流水线吞吐（`benchmarks/g80_pipeline.py --count 20 --batches 20`，一次发 20 条
`tools/list` 再读 20 条回包）：

| 版本 | 每批 p50 µs | 每请求 p50 µs | 吞吐（按批 p50） |
|---|---:|---:|---:|
| 快路径前（`%TEMP%\g80-pipeline-base.log`） | 14402.5 | 720.1 | 1,389 req/s |
| 快路径后（`benchmarks/g80-pipeline.json`） | 6621.2 | 331.1 | **3,021 req/s** |

### 5.3 结论：还能不能继续提升

**`tools/list` 的单条延迟已经从“一帧”降到 1.4–1.9 ms。** 引擎侧 dispatch 只有 39.5 µs，
39 KB 响应的序列化只有 29.9 µs；剩下的 1.8 ms 主要是 IO 线程 500 µs 的轮询粒度、
localhost 往返和客户端读取，不再由主线程帧率决定。

还能做的，按收益排序：

1. **`agent/snapshot` / `workspace.read` 仍在 ~7 ms 的帧下限**。它们不是幂等发现：
   snapshot 带 `call_count`、`last_call`、runtime 状态；workspace.read 会改调用统计、
   事件与撤销上下文。要压到亚毫秒，需要把这些状态也做成不可变快照或接受“快照略旧”，
   属于语义变更，不建议只为延迟做。
2. **批量/流水线仍有空间**。当前 20 条一批可到 3.0k req/s（p50），单条延迟不变；
   如果 agent 一次返回多个并行工具调用，客户端应直接流水线发送，而不是逐条等回包。
   再往上需要新增 `tools/batch` 或让 IO 线程处理更多只读方法，收益是吞吐不是单条延迟。
3. **`agent/snapshot` 去重（收益小，不建议为此破契约）**：`capabilities` 与
   `tools` 各 69,429 B，完全重复；只留一份可把 139.5 KB 降到约 70 KB，
   但 serialize 只有 98.8 µs，省不下 1 ms，且会改对外响应形状。
4. **继续压 JSON/缓存（已接近极限）**：`tools/list` serialize 29.9 µs、
   `workspace.read` 35.9 µs，已没有可观的本地收益。

所以本轮的性能结论是：**单条 `tools/list` 已从 7.0 ms 降到 1.4–1.9 ms，流水线吞吐约 3.0k req/s；
其余方法单条仍在 ~7 ms 的帧调度下限，继续压需要改语义或协议，而不是继续优化 JSON。**

## 6. 构建与回归

- 构建：`%TEMP%\g80-build-20.log` EXIT=0（约 14 s，runtime 局部变量改名；其余回归在
  `g80-build-19`，G80 network 在 `g80-build-20` 复跑）；构建前杀
  `godot.windows.editor*`，`modules_enabled.gen.h` 必须含 `MODULE_AGENT_ENABLED`。
- 真机回归（`g80-build-19` / network 为 `g80-build-20`）：
  - G1 83/0（`g80-reg-g1-final.log`）
  - G2 103/0（`g80-reg-g2-final.log`）
  - G3 187/0（`g80-reg-g3-final.log`）
  - C6 3/3，read 23 / write 42 / danger 53（`g80-reg-c6-final.log`）
  - G64 43/0（`g80-reg-g64-final.log`）
  - G65 75/0（`g80-reg-g65-final.log`）
  - G76 167/0（`g80-reg-g76-final.log`）
  - G7 external PASS（`g80-reg-g7-final.log`）
  - G80 network 21/0（`g80-network-final2.log`）
  - G80 export 11/0（`g80-export-final.log`）
- 契约：`tools/check.py` → 105 tools / 12 capabilities / 92 Python files；
  `tools/gen-tool-specs.py --check` 通过。

## 7. 已知边界

- 导出游戏不带 agent；带 agent 的 `template_debug` 需要先把
  `audio_playback.cpp`、`world_tools.cpp`、`project_tools.cpp` 的 editor-only
  分支拆干净，不在本轮范围。
- `runtime.multiplayer` 只封装 ENet + SceneTree 的 MultiplayerAPI，不实现
  WebSocket/WebRTC transport，也不做 NAT 穿透/中继。
- `runtime.xr` 不做头显渲染循环，只做 `XRServer` 初始化/状态/世界缩放；
  无接口环境返回 `unsupported`，不是失败。
- 导航等待上限 64 ms；超大 navmesh 首次构建超过该上限时仍可能返回空路径，
  此时 `iteration` 会保留旧值，调用方应重试。
