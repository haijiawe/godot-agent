# G64 十四项 v1/v2 能力缺口

> 状态：已完成。真机 `tests/g64_fourteen_capabilities.py` 在 G64 时 headless 43/0、真窗口 44/0（`%TEMP%\g64-test-6.out`、`g64-test-headful-5.out`，构建 `%TEMP%\g64-build-16.log`）；G83/G84 追加 grouped 内部过渡、`scene.batch atomic=true` 回滚后为 **53/0**（`%TEMP%\g84-g64-6.log`）。工具面从 59 增至 62（新增 `scene.batch`、`engine.render`、`engine.relaunch`），能力位仍为 12。
>
> **G253 后续变更**：多文件日志聚合改由 `logs.query source=file` 提供，`logs.file` 独立入口已删除；G253 回归 53/0。

## 1. 这十四项是什么

| # | 能力 | 入口 | 关键行为 |
|---|---|---|---|
| 1 | AnimationTree `Object` 参数 | `animation.tree action=set parameters` | 接受 `null`、`{"resource":"res://..."}`、`{"node":"/root/..."}`、`res://` / `node://` 字符串；按 `PropertyInfo.hint_string` 做 `is_class()` 校验 |
| 2 | 播放中编辑 AnimationTree | `animation.tree action=set` | `active=true` 时写 `parameters`，写完保持 active 并回读 `changed` |
| 3 | 状态机类型/分组 | `animation.tree_graph action=machine.set`、`animation.tree_query` | `state_machine_type=root/nested/grouped/group`；返回 `machine_path`、`machine_changed`；查询顶层直接给 `state_machine_type` |
| 4 | 音频实时 DSP | `audio.mutate effect.add type="AudioEffectAgentDSP"` | 新增 `gain_db`、`drive`、`tone`、`low_cut_hz`、`mix`；增益、tanh 饱和、低通/低切、干湿混合 |
| 5 | 音频逐 send 增益 | `audio.mutate bus.set send_gain_db`、`audio.query` | 在源总线效果链末尾维护 `AudioEffectAgentSendGain`；`-80..24 dB`，查询回 `send_gain_db/has_send_gain` |
| 6 | 材质离屏预览 | `material.query preview=true` | 走 `EditorResourcePreview` 异步队列；命中回 `preview:{width,height,format,bytes,base64}`，未命中回 `preview_pending=true`；顶层带 `preview_encoding=base64`、`preview_mime=image/png` |
| 7 | 3D gizmo 鼠标拖拽手势 | `editor.view action=drag space=3d` | 支持 `viewport_index` 0..3；返回 `selected_before/selected`；默认只保证指针手势送达，G84 起 `deterministic=true` 命中 16 px 内平移箭头后按轴执行既有 `translate` 变换 |
| 8 | TileMap/GridMap 跨场景批量 | `scene.batch` | `kind=tilemap/gridmap`、`scenes` 1..32、`operations` 1..512；默认逐场景 load→instantiate→改节点→pack→save；G84 起 `atomic=true` 先全部准备再统一保存，失败按原始字节回滚；G96 扩到 `kind=node` 的 set/add/remove/rename/move |
| 9 | 多进程日志聚合 | `logs.file paths/scan/directory` | 合并最多 32 个日志尾部，按 mtime 排序后取最后 `lines`；返回 `files`、`entries(file/line/mtime)`、`matched/returned/truncated` |
| 10 | 外部桥事件持久化 | `agent/subscribe since_seq` | 事件逐条追加 `user://agent_events.jsonl`（>8 MB 轮转 `.1`），重启恢复 `next_event_seq`；内存环淘汰后从文件回放；允许 `"task"` 前缀过滤 |
| 11 | 长任务进度/流式结果 | `resource.import` + `agent.subscribe` | 发 `task.queued/task.progress/task.finished`；进度含 `task_id/total/completed/percent/status/last_path/last_ok/step_ms/elapsed_ms` |
| 12 | 任务归档压缩/加密、跨进程写保护 | `task.cleanup archive_compression/archive_password/restore_password` | `FileAccessCompressed`（magic `TASK`、ZSTD、8 KB block）或 `FileAccessEncrypted`（AES256）；按文件头 `GDEC`/`TASK` 自动识别；`user://agent_tasks.json.lock` 目录互斥（100×10 ms，>10 s 视为陈旧锁） |
| 13 | 进程启动设置 | `engine.relaunch` | `runtime.control` / T3 / dry-run / 确认门；`args` ≤64、`project_path`、`quit_current`、`open_console`；启动新进程而不是原地改启动参数 |
| 14 | 渲染设置 | `engine.render` | `editor.control` / T2 / dry-run；`action=get/set`、`viewport=root/editor_3d`；MSAA 2D/3D、SSAA、TAA、debanding、3D scaling mode/scale、mesh LOD threshold；`-1` 表示不改 |

## 2. 实现位置

| 区域 | 文件 |
|---|---|
| AnimationTree | `engine/modules/agent/animation/animation_tools.cpp`：`is_tree_parameter()`、`validate_tree_parameter(... p_scene_root ...)`、`read_state_machine_type()`、`machine.set`、`tree_snapshot()` |
| 音频 DSP / send gain | `engine/modules/agent/audio/agent_dsp_effect.h/.cpp`、`agent_send_gain_effect.h/.cpp`、`audio_tools.cpp`、`register_types.cpp` |
| 材质预览 | `engine/modules/agent/material/material_tools.cpp`：`base64_encode()`、`material_preview_result()` |
| 3D 拖拽 | `engine/modules/agent/editor/editor_view_tools.cpp`：`action=="drag"` 的 `space=2d|3d` |
| 跨场景批量 | `engine/modules/agent/scene/scene_batch_tools.h/.cpp` |
| 日志聚合 | `engine/modules/agent/logs/log_tools.cpp`：`tool_logs_file()` |
| 事件持久化 | `engine/modules/agent/agent_host.h/.cpp`、`external/external_server.cpp` |
| 任务进度 | `engine/modules/agent/resource/resource_import.cpp` |
| 任务归档/锁 | `engine/modules/agent/core/task_store.cpp` |
| 进程启动/渲染 | `engine/modules/agent/engine/engine_tools.h/.cpp` |
| 契约 | `specs/tools/{animation,audio,material,editor,scene,logs,task,engine}.toml`、`register_tools.cpp`（生成物） |

## 3. 真机验收

`tests/g64_fourteen_capabilities.py` 在一个临时工程里覆盖十四项能力：

- 工具面 62 个，`scene.batch` / `engine.render` / `engine.relaunch` 均在位；
- 日志 scan 与显式 `paths` 两种入口；
- 渲染 get/set/debanding 与 dry-run 不生效；
- 启动规划 dry-run，并真实启动 `--version` 子进程、断言当前进程继续存活；
- 2 个 TileMap 场景 + 2 个 GridMap 场景批量保存；
- DSP 效果器进链、逐 send 增益原地更新；
- 压缩归档、错误密码拒绝、正确密码恢复；
- Object 参数接受 typed resource（`AnimationNodeObserverBlendSpace`）并回读其 class，错误 class 拒绝；
- 异步导入完成并产生可持久回放的 task 进度事件；
- 事件在内存环淘汰后仍能从文件回放；
- 真窗口额外验证材质预览 PNG 与 base64。

同构建回归：G1 83、G2 103、G3 187、G14 66、G15 113、G16 106、G17 112、G18 31、G19 38、G20 51、G21 56、G22 33、G23 57、G24 79、G25 55、G26 65、G27 36、G28 51、G29 27、G30 26、G31 35、G32 21、G33 29、G34 16、G35 28、G36 27、G37 10、G38 28、G39 17、G39B 13、G40 24、G41 36、G42 34、G43 15、G44 46、G45 30、G46 47、G47 34、G48 12、G49 15、G50 11、G51 16、G52 13、G53 27、G54 12、G55 17、G56 20、G57 22、G58 24、G59 26、G60 36、G61 43、G62 23、G63 16，均 0 失败。

## 4. 边界

1. **Object 参数**的 `resource` 分支有正向真机断言（`AnimationNodeObserverBlendSpace`）与错误 class 拒绝；`node` 分支按 `PropertyInfo.hint_string` 做 `is_class()` 校验，但没有自定义 Node 类型参数的夹具，因此只有代码路径与负向覆盖。
2. **3D drag** 是手势注入；命中 gizmo 后的实际变换不保证。需要确定性变换时用 G55–G58 的 `translate/scale/rotate`。
3. **`scene.batch` 默认不是跨场景原子事务**：`atomic=false` 逐场景保存，中途失败会留下已保存的前几个场景；G84 起 `atomic=true` 才两阶段提交并按原始字节回滚，G96 起还支持 `kind=node` 的节点图操作。
4. **`logs.file scan` 只扫一层目录**，最多 32 个文件；不按进程 ID 分组，也不递归。
5. **事件文件**固定 `user://agent_events.jsonl`，8 MB 轮转为 `.1`；不提供自动清理 API。
6. **任务归档**的压缩与加密互斥；密码是明文参数（8..256），没有环境变量/密钥文件入口。
7. **`engine.relaunch`** 真机实际启动过 `--version` 子进程并断言当前进程继续存活；`quit_current=true` 的“启动后退出当前进程”仍未在自动化测试中执行，避免测试进程自杀。启动参数固定追加 `--editor`，只能启动编辑器进程，不能启动游戏/无编辑器进程。
8. **`engine.render` 只改实时 `Viewport`**，不写项目设置、不持久化；`-1` 表示该字段不改。
9. **材质预览**要求材质已保存为 `res://` 资源；首次调用可能 `preview_pending=true`，headless 没有渲染输出。
10. **状态机类型**只改 `AnimationNodeStateMachine.state_machine_type`；`grouped` 的分组过渡端点（`group_start_transition/group_end_transition`）是引擎私有 API，本工具不编辑分组内部过渡。
