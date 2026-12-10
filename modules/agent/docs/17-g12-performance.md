# 17 · G12：IO 线程、紧凑批量与可测尾部延迟

> 状态：**G12 代码、真机测试与 30 轮复测完成**。G11 指出的三件事已经落地：外部桥不再在主线程解析 NDJSON，`scene.mutate` 增加 `count/name_prefix` 紧凑 create，`external/stats` 与客户端 p99 一起构成可测的尾部口径。100 节点 × 30 轮下，v2 紧凑 create 的客户端 p50 为 **10.85 ms**（v1 10.19 ms，1.07×），p99 **12.73 ms**；读分发 p99 **8.06 ms**，全部低于 `docs/00-plan.md` §8 的 20 ms 全链路 RTT 预算。**这不等于 v2 全面最快**：p50 只是追平，且基准仍是一台机器、一个夹具、单客户端。G13 已补上 G12 留下的慢读/第二客户端边界，见 [18-g13-external-robustness.md](18-g13-external-robustness.md)。

## 1. 问题从哪来

G11 的结论不是“C++ 核心慢”，而是外部路径慢：

| G11 现象 | 根因 |
|---|---|
| v2 create/redo 客户端 p50 约 v1 的 2 倍 | 100 个操作对象的 JSON 体积与逐项校验；主线程每帧还要解析 |
| v2 读分发 p99 57.41 ms | 主线程逐帧轮询 + 解析 + 分发；60 Hz 单帧等待已经占 16.7 ms |
| “IO 线程”只写在文档里 | `AgentHost::_on_process_frame()` 直接调用 `external->poll()`，模块没有创建线程 |

G12 只做这三项，不扩 animation/tilemap/audio。

## 2. 改动一：真实 IO 线程

`engine/modules/agent/external/external_server.{h,cpp}` 改成两段式：

| 线程 | 职责 |
|---|---|
| IO 线程 | `TCPServer::listen/take_connection`、`StreamPeerTCP::poll/get_partial_data/put_data`、按行解析 NDJSON、坏 JSON/4 MiB 超限直接回错误、请求入队、响应出队写回 |
| 主线程 | `poll()` 从队列取请求，调 `AgentHost::call_tool_ex()`；响应在主线程 `JSON::stringify` 后入响应队列 |

关键约束：

- IO 线程**不碰** `EditorInterface`、`UndoRedo`、`SceneTree`、`ToolRegistry`；只做 socket 与 JSON。
- 主线程每帧最多处理约 **4 ms** 的请求，剩余留到下一帧；单个工具调用不会被抢占，4 ms 只是批处理上限。
- 新连接会清空旧连接遗留的请求/响应，并用 `connection_id` 丢弃旧连接响应，避免跨客户端串包。
- 停止时置 `stop_requested`、唤醒条件变量、`wait_to_finish()`，再清队列。
- 按字节缓冲 NDJSON，只在拿到完整换行后做 `String::utf8`，修复 UTF-8 码点跨 TCP 分片被截断的问题。

新增 `external/stats` JSON-RPC 方法（需要先 `initialize`，不是产品工具），返回：

```text
listening, connection_id, requests, responses, parse_errors,
bytes_in, bytes_out,
parse_us_total/max, queue_wait_us_total/max,
dispatch_us_total/max, serialize_us_total/max, write_us_total/max,
queued_requests, queued_responses
```

## 3. 改动二：紧凑 create 批量

`scene.mutate` 的 `operations` 现在接受：

```json
{"op":"create","type":"MeshInstance3D","parent":"/root/Main",
 "count":100,"name_prefix":"G11Node_"}
```

规则：

- `count` 只对 `create` 有效，必须是 `INT`，范围 `1..256`；
- 有 `count` 时必须给非空 `name_prefix`，不能再给 `name`；
- 生成的节点名是 `name_prefix + 1..count`；首个名字必须通过 `validate_node_name()`；
- 展开后仍走原来的 create 校验、属性类型转换和**一个 `UndoRedo` action**；
- 展开后的总操作数仍不得超过 256，超限返回 `too_large`，且不产生部分修改。

实现时踩到一个真实缺陷：`Dictionary` 是 copy-on-write，展开循环里直接 `Dictionary child = base; child["name"]=...` 会让所有子项共享同一张底层 map，最终全部变成最后一个名字（例如 `A_3`、`A_32`、`A_33`）。修复是写入前 `base.duplicate()` / `child.duplicate()`；`tests/g12_compact.py` 用精确名字断言锁住这个回归。

## 4. 结果

同机、同夹具、100 节点 × 30 轮；v1 仍是 `dist/godot.windows.editor.x86_64.console.exe`，v2 是 G12 工作树构建。客户端往返，单位 ms：

| 工作负载 | v1 p50 | v1 p99 | v2 紧凑 p50 | v2 紧凑 p99 | v2/v1 p50 |
|---|---:|---:|---:|---:|---:|
| 创建 100 节点 | 10.19 | 13.56 | **10.85** | **12.73** | 1.07× |
| undo 整批 | 7.90 | 11.93 | **6.45** | **11.59** | 0.82× |
| redo 整批 | 8.15 | 10.14 | **7.52** | **8.78** | 0.92× |
| 读分发 | 6.83 | 16.40 | **6.98** | **8.06** | 1.02× |

和 G11 的同一夹具对比：

| 指标 | G11 v2 对象数组 | G12 v2 紧凑 | 变化 |
|---|---:|---:|---:|
| create p50 | 20.46 ms | 10.85 ms | −47% |
| create p99 | 61.65 ms | 12.73 ms | −79% |
| read p99 | 57.41 ms | 8.06 ms | −86% |
| 请求字节数（30 轮） | 370,670 B | 102,260 B | −72% |
| IO 解析总耗时（30 轮） | 26.5 ms | 11.6 ms | −56% |

对象数组模式在 G12 同一二进制上仍然是可用的，30 轮 create p50 10.88 ms、p99 15.67 ms；紧凑模式的主要收益是请求体积、解析耗时和尾部，而不是把 p50 再拉出一个数量级。

`external/stats` 的 30 轮快照（紧凑）：

```text
requests=643 responses=642 parse_errors=0
bytes_in=102260 bytes_out=2641365
parse_us_total=11640 parse_us_max=77
dispatch_us_total=404440 dispatch_us_max=12270
serialize_us_total=50025 serialize_us_max=1022
write_us_total=37777 write_us_max=202
queue_wait_us_total=5372423 queue_wait_us_max=2255085
```

`requests` 比 `responses` 多 1，是因为最后一次 `external/stats` 自身已经入队、但统计快照在它的响应入队前读取；不是丢包。`queue_wait_us_max` 约 2.25 s 来自引擎启动后主循环尚未开始处理第一批请求的窗口，是启动阶段的一次性值，不是稳态尾部；稳态尾部看客户端 p99 和 `dispatch_us_max`。

## 5. 验证

| 套件 | 结果 |
|---|---|
| `tests/g12_compact.py` | **20 PASS / 0 FAIL**：精确名字、单 action undo/redo、多紧凑操作、count 边界、`too_large` 不改场景、stats、UTF-8 跨 TCP 分片 |
| `tests/g11_workflow.py` | 44 PASS / 0 FAIL（50 节点计划→材质→保存→undo/redo→证据验收） |
| `tests/g7_external.py` | PASS（10 组） |
| `tests/g8_editor_task.py` | PASS（50 项 / 0 FAIL） |
| `tests/g9_task_loop.py` | PASS（43 项） |
| `tests/g10_task_verify.py` | PASS（52 项） |
| `python tools/check.py` | 28 工具 / 12 能力位 / 19 个 Python 文件，OK |
| `python tools/gen-tool-specs.py --check` | OK |

构建：`%TEMP%\g12-build-3.log`，`BUILD_EXIT=0`，18.08 s（增量，`scene_mutate.cpp` + 链接；此前的 IO 线程构建见 `g12-build-1.log` / `g12-build-2.log`）。

复现：

```powershell
python benchmarks/g11_native.py --v1-root ..\godot-agent-main --nodes 100 --rounds 30 --v2-create-mode compact
python tests/g12_compact.py
```

原始数据：`benchmarks/g12_results.json`（紧凑）、`benchmarks/g12_objects_results.json`（对象数组对照）。

## 6. 边界与未验证项

- **不是全面性能结论**：一台机器、一个夹具、单客户端、30 轮；没有 1000+ 节点、冷启动、内存、多客户端并发、长会话、LLM 流式对帧的影响。
- **p50 只是追平**：v2 紧凑 create 10.85 ms vs v1 10.19 ms，1.07×；不能据此说 v2 比 v1 快，只能说外部批量路径不再有 2 倍差距。
- **尾部是单次基准的 p99**：p99 受机器负载影响；G11 已记录同机 20%–100% 波动。G12 的判据是 30 轮 p99 均低于 20 ms，不是单次极值。
- **线程模型未做压力测试**：当前外部桥刻意一次只服务一个客户端；多客户端、客户端半包/慢读、停止时正在 `put_data` 的阻塞场景没有专门压测。
- **4 ms 是协作式预算**：单个工具调用（例如 100 节点 create 约 4–12 ms）不会被 4 ms 截断；工具内部没有检查点，这一点与 G11 的 `timeout_ms` 语义一致。
- **`external/stats` 是诊断入口**，不计入 28 个产品工具；不要把它写进对外工具面。

一句话：**G12 把“IO 线程、紧凑批量、可测尾部”从设计主张变成了真机数据；v2 的外部路径现在与 v1 同量级，p99 进入预算，但仍不是“全面最快”的证据。**

## 7. 发布包

| 项 | 结果 |
|---|---|
| 包 | `dist/godot-agent-v2-<commit>.zip`，约 74.9 MB，单根 `godot-agent-v2/` |
| `package.py --check --with-exe` | **11 项 PASS**（必选文件、commit、28 工具、zip 可读、单根、manifest、包 README、无绝对路径、无仓库状态、大小、引擎二进制） |
| 包内 G12 | `G12_COMPACT=PASS PASS=20 FAIL=0` |
| 包内 G11 | `G11_RESULT=PASS PASS=44 FAIL=0` |
| 包内 G10 | `G10_RESULT=PASS` |
| 包内 G9 | `G9_RESULT=PASS` |
| 包内 G8 | `G8_RESULT=PASS`，`G8_FAILURES=0` |
| 包内 G7 | `G7_RESULT=PASS` |

打包与包内测试日志：`%TEMP%\g12-package-1.out`、`%TEMP%\g12-package-check-1.out`、`%TEMP%\g12-pkg-*.out`。
