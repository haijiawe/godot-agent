# 334 — 外置桥背压、编辑器空指针守卫与 `scene.query` 探针口径

日期：2026-12-15
前置：`docs/333`（A 类守卫 + profile signature），HEAD `41f56983`

## 1. 外置桥不再把「读得慢」当成「坏客户端」

**现场**（`g13_external_robust`）：单连接流水线写 240 条 `tools/list` 后 2 秒不读，引擎在
`drop_client` 打出的现场是 `pending=11535420`（11.5 MB），随后连接被重置，探针报
`external bridge closed the connection`，前 7 条检查全绿、第 8 条起全崩。

**根因**：一次 `read` 就把 240 条请求全读进 `client.incoming`，解析循环逐条产出响应；主线程
按 `connection_id` 把响应塞进 `responses`，写循环每帧最多搬 64 条进 `client.outgoing`。
请求是一次性读完的，所以「少读点输入」并不能挡住输出堆积 —— 堆积发生在响应侧，而
`kMaxPendingOutputBytes`（8 MiB）是硬上限，越过就 `drop_client`。于是**客户端只是暂时不读，
工作却全被丢弃**。

**修法**（`external/external_server.cpp` / `.h`）：

- 读侧：`client.outgoing` 未发部分超过 `kMaxPendingOutputBytes / 2` 时，本帧不给该客户端
  `get_available_bytes()`（`stat_input_backpressure` 计数），不读它的输入。
- 解析侧：`while (true)` 顶部同样的判断，命中就 `break`，剩下没解析的字节留在
  `client.incoming` 等客户端读走再解析。
- **响应侧（关键）**：给 `Client` 加 `deferred`（`Vector<String>`）与 `deferred_bytes`。写循环
  冲刷 `deferred` 进 `outgoing` 直到超过软上限；主线程把响应投递到某客户端时，若它的未发数据
  已超软上限，就进该客户端的 `deferred`，而不是 `responses` 队列。
  早期版本用 `responses.push_front()` 回退，结果**队头阻塞**：被卡客户端的响应卡在最前面，
  其它客户端的 `initialize` 排在 500 条响应之后，探针报 `could not get a client slot`。改成
  每客户端独立队列后队列顺序保住（回复 id 严格升序），其它连接也照常被服务。
- 硬上限只留一处：`deferred_bytes > kMaxDeferredOutputBytes`（64 MiB）才断连，语义是「一直发
  请求又一直不读」的病态客户端；`outgoing` 的 8 MiB 硬上限保留，用于单条超大响应。
- `external/stats` 新增 `deferred_output_bytes`；`drop_client` 从临时 `fprintf` 改为常驻的
  `ERR_PRINT`（带未读输出字节数与未解析输入字节数），便于线上定位。

**探针口径同步**（`tests/g13_external_robust.py`）：原来的 `slow client output cap disconnect`
断言「超上限必须断连」，与新策略相反，改为三条更强的契约：

| 检查 | 断言 |
| --- | --- |
| `stalled client keeps its connection` | `slow_client_disconnects == 0` |
| `stalled client output stays bounded` | 卡住期间 `pending_output_bytes <= 8 MiB` |
| `stalled client receives every reply` | 恢复读之后 500 条回复 id 严格有序、一条不少 |

结果：`G13_EXTERNAL_ROBUST=PASS PASS=16 FAIL=0`。

## 2. 无 `project.godot` 时 `scene.create` 让编辑器崩溃（真 bug）

`g313_scene_list` 起 headful 编辑器调 `scene.create`，外部桥连接被重置
（`ConnectionResetError 10054`），`engine.log` 只有 `CrashHandlerException: Program crashed`。
逐项对照（`%TEMP%\g313_repro.py`，含 `copy/bare/bare2/.../bare7` 变体）后确认：**只有目录里完全
没有 `project.godot` 时崩**；空 `project.godot`、`gl_compatibility` 都正常。

用 `std::fprintf(stderr, ...) + fflush` 打点逐层收敛到：无 `EditorNode` 时 `_ensure_dock()` 直接
返回、`EditorDockManager::get_singleton()` 为 null，但 `PreviewService::capture_editor_image`
仍然走到 `EditorNode::get_editor_main_screen()`，而 `editor/editor_node.h:789` 的实现是
`return singleton->editor_main_screen;` —— **对 singleton 无空判**。`editor_view_tools.cpp:60`
的 `_main_screen()` 是唯一做了空判的同名入口。

修法（`visual/preview_service.cpp`）：在 `EditorInterface` 空判之后、取 main screen 之前，若
`EditorNode::get_singleton() == nullptr` 就返回空图和 `reason="editor_unavailable"`，不再触到
无守卫的 getter。

## 3. `scene.query` 探针缺 `scene_path`

`g115_multi_client` / `g146_external_policies` 都在 headless 编辑器里用 `scene.query` 当「被
允许的读工具」样本，但从不传 `scene_path`，而 headless 下没有 edited scene，工具正确返回
`precondition_failed: there is no edited scene and scene_path was not provided`。产品行为没问题，
是探针口径过时。两条探针改为 `{"scene_path": "res://main.tscn"}`（fixture 自带该场景，走
`query_packed_scene` 的资源路径，headless 可用），并把 g146 里 alice/bob 的对照调用、批处理
条目一并带上 `scene_path`，让差异只剩策略本身。

## 验收

- `g13_external_robust`：`PASS=16 FAIL=0`
- `g313_scene_list`：`RESULT: PASS`
- `g115_multi_client`、`g146_external_policies`：`RUN_PASS`（-j 1 单进程）
- `run_all --filter 'g13|g115|g146|g313' -j 1` → `RUN_SUMMARY=4/4 failed=0`
- `python tools\check.py` → `checks: OK`（173 工具 / 25 岗 / 13 playbook / 49 skill / 278 py）