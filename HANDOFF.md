# v2 交接：现在到哪、下一步做什么

> 这份文件不是设计散文，是给下一个会话的**防忘清单**。
> 长期方案在 [docs/00-plan.md](docs/00-plan.md)；契约在 [docs/01-g0-contracts.md](docs/01-g0-contracts.md)；
> 真实验收数据在 [docs/04-g0-acceptance.md](docs/04-g0-acceptance.md)、[docs/05-g1-acceptance.md](docs/05-g1-acceptance.md)、
> [docs/06-g2-patch-acceptance.md](docs/06-g2-patch-acceptance.md) 与 [docs/07-g3-scene.md](docs/07-g3-scene.md)。

## 1. 当前状态

| 项 | 状态 |
|---|---|
| v1 | **冻结**，tag `v1-final`；`main` 只保留 v1 参考，不再加 114 工具面的新功能 |
| v2 | 分支 `v2`；G0、G1 内核、G2 工作区切片、C6 游戏进程、G3a 场景切片（含节点句柄与 4096 上限、`base_version`、按 `UndoRedo` 历史隔离的场景版本、信号连接与参数签名校验、节点组、PackedScene 实例化、批量 delete 动态确认门）、G3b 资源核心与异步导入（含 8 路径批量导入动态确认门）已验收；文档见 `docs/00`–`07` |
| G0 实现 | `engine/modules/agent/` C++ 模块、原生 `AgentDock`、G0 的 5 个产品工具、runtime 进程管理、编辑器插件探针、Python 验收驱动 |
| G0 验收 | **2026-12-01 收口轮 10/10 通过**：1 MB create patch p50 `16.044 / 19.583 / 19.597 ms`（门限 30）；1000 节点热查询 p50 `3.330 / 4.603 / 3.567 ms`、p99 `4.879 / 6.273 / 4.925 ms`；dispatch p99 `31–48 µs`、RTT p99 `16.5–18.1 ms`；无头截图 `unsupported`；120 帧空闲 p50=1 µs、max=4 µs。日志 `%TEMP%\g0-final-10.out`。同机负载 48–100%（8 个 `worldctl`），调度尖峰窗口仍会偶发单项超门限，验收以连续 3 轮全绿为准 |
| G1 实现 | 会话、12 能力位、`requires[]`、确认门 token、取消、软超时、写串行、512 条审计；G1 当时 5 个产品工具 |
| G1 验收 | L1 原生单测 5 组/108 断言；L2 假服务端 32 条；L3 真机 79 条连续 3 次 0 失败；当前工具面下按 20/9/16/20 重新通过（83/0） |
| G2 实现 | `workspace.apply_patch` 支持 update/delete、`base_hashes`、批量原子性、幂等重放、W6 回滚；`sha256_hex` 修复为固定 64 位；新增 `workspace.search` 的 text/regex/symbol、include/exclude、上下文、游标分页；`workspace.diagnostics` 接入 `GDScriptAnalyzer`；`workspace.symbols` 用 `GDScriptParser` AST 做只读符号索引、过滤、分页与 `mtime + size` 缓存；`git.checkpoint/restore` 用临时 index + 独立 ref 快照 agent 改过的路径 |
| G2 验收 | patch 44 项 + search 13 项 + diagnostics 10 项 + CodeService 19 项 + Git 17 项，合计 103 项连续 3 次 0 失败（含 W6/W9 与符号缓存）；G1 L2 32 / L3 83；G0 2026-12-01 连续 3 轮 10/10 |
| C6 验收 | 无 `--editor` 游戏进程三档：只读 7 / 写档 10 / 危险 13 个产品工具，每档 20 项断言，连续 3 次 3/3；`editor.*` 为零、`scene.query` 无 `scene_path` 返回 `unsupported`、不崩溃；真窗口危险档一次通过（`tests/c6_game.py`，见 `docs/05` §5.1） |
| G3a 实现 | `scene.mutate`：create/delete/set/reparent/connect/group、`create` 支持 `type | scene_path` 实例化与 `groups`、dry-run、批量预校验、单 `EditorUndoRedoManager` action、重名 warning、删除子树统计、`editor_only`；批量 delete 动态确认门（2 个 delete 操作或 10 个节点触发 `confirmation_required`，host 按 session+tool+args 摘要签发一次性 token）；`scene.open`：打开/重载 `.tscn/.scn`、未保存冲突；`scene.save`：保存/save-as、确认门、覆盖与只读保护、失败恢复原字节；`scene.query` 返回真实 `scene_path`、节点 `groups`、实例根 `scene_file_path`、`include_handles` 节点句柄与 `scene_version`；`SceneNodeStore` 节点租约（ObjectID + 场景根 ObjectID、不持强引用、会话释放、4096 上限）；`scene.mutate` 支持 `handle` / `parent_handle`、独立 `stale_handle`、`base_version` 乐观并发（`AgentHost` 按 `UndoRedo` 历史对象隔离维护版本，`version_changed` 只推进对应场景）与信号 `connect`（参数个数/默认参数/Variant 类型/Object 继承校验，持久化 flags、Undo 断开/redo 恢复） |
| G3a 验收 | `tests/g3_smoke.py` 真机 187 项断言 0 失败（含句柄复用、跨会话未知句柄、删子树/场景切换 stale、reparent/undo 不失效、版本增长/冲突/undo 后冲突/跨场景隔离、信号连接/重复拒绝/签名拒绝/默认参数/Object 兼容/undo/redo/持久化、组创建/增删/undo/redo/保存重开、PackedScene 实例化/属性/边界/undo/redo、批量 delete 确认门/token 单次/undo 后新 action 不回收节点、预生成 4200 节点场景的 4096 句柄上限与 `too_large`）；100 节点批量创建一次 undo 全回退、redo 恢复；dry-run 不改场景；批量失败无部分节点；reparent 后 owner 保持；open/save/save-as/只读/覆盖保护全通过；同一普通构建上 G1 83、G2 103、G3b 102、C6 3/3 全部 0 失败 |
| G2 契约 | `specs/capabilities.toml` + `specs/tools/*.toml` 为单一来源；`tools/gen-tool-specs.py` 生成 `register_tools.cpp`；`tools/check.py` 无引擎门通过（18 工具 / 12 能力位 / 9 个 Python 文件） |
| 当前二进制 | `D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe`，v2-only 普通构建（`tests=yes` 已用于 L1，随后已恢复）；G0/G1/G2/G3a/G3b/C6 均在该普通构建上重跑通过 |
| 推送 | 已推送：节点句柄与资源 `stale_handle` 实现 `389a693`/`c19dda7`，`scene_version`/`base_version` 实现 `9763398`，信号连接实现 `af982d6`，文档 `8bcb00a`；组/实例化/批量确认门 `c3409e4`/`0137dca`；版本隔离/connect 签名/批量导入确认门 `eb30a8f`、文档 `f3e1d73`；4096 句柄上限测试 `b3e3380`、patch 预览/拼接优化 `9a70969`、`text_to_bytes` 单次拷贝 `0c3208a`、文档 `380893b`/`ff7e58b`；本轮 patch 流式解析/场景拓扑缓存 `75597c2`、收口文档 `a284228`，`origin/v2` 已同步 |

## 2. 已定决策（不要反复推翻）

1. **核心用 C++**，编译进 Godot 4.8 编辑器；不转 GDExtension，不嵌 WebView。
2. **Rust 只做可选控制面**：MCP / 多模型 / 外部 agent；不进入引擎热路径。
3. **Python 只做工程工具**：生成器、检查器、打包、真机测试驱动。
4. **GDScript 只做用户项目脚本**：工具分发、场景操作、UI 不允许用 GDScript 写热路径。
5. **内部调用不走 JSON**：`ToolCall` / `ToolResult` 直接传 `Variant`；JSON-RPC 只做外部适配。
6. **工具面目标 24 个高层工具**，不照搬 v1 的 114 个低层工具。
7. **场景改动必须 `UndoRedo`**；资源 `mutate` 只改内存、不写盘，落盘必须走确认门 + `dry_run`。
8. **不覆盖用户文件**：代码修改必须 `mtime + sha256` 冲突检测，危险修改前打 Git 检查点
   （当前由 agent 显式调用 `git.checkpoint`，patch 前自动触发尚未拍板）；
9. **不做运行中 C++ 热替换**：改 `agent` 模块自身源码必须外部编译、关旧编辑器、起新二进制。
10. **“操控一切” = 六个控制面 + 游戏命令桥**：场景 / 资源 / 编辑器 / 运行时 / 工作区 / 游戏注册命令；
    不做任意 shell、任意进程、任意内存写、凭据读取、反作弊绕过。

## 3. G0 已完成范围

目标：空项目里完成“生成 Player 场景 → 查询 → 运行 → 截图 → 收尸”，不接真模型，先手工触发。

- [x] `engine/modules/agent/` C++ 模块骨架（`config.py`、`SCsub`、`register_types`）。
- [x] 原生 `AgentDock`：模式、工程路径、可见工具、命令输入、最近调用、run 状态。
- [x] 5 个工具：
  - [x] `workspace.read`：4 MiB 上限，UTF-8 / BOM，sha256，分页；
  - [x] `workspace.apply_patch`：unified diff、`dry_run`、`base_hashes`、整批回滚、备份；
  - [x] `workspace.diagnostics`：`GDScriptParser` + `GDScriptAnalyzer`，不执行脚本；
  - [x] `scene.query`：`scene_path` 只读载荷 + 当前编辑场景；单场景缓存；
  - [x] `runtime.run`：`start/query`、随机端口 + token、ready marker、截图、停止/强杀。
- [x] 真实任务：创建 `Player` 场景 + 移动脚本 → 运行 → 截图。
- [x] dispatch、RTT、帧、patch、scene 原始数据写入 [docs/04-g0-acceptance.md](docs/04-g0-acceptance.md)。

> G0 的工具面是历史快照（5 个）；G2 增加 search、diagnostics、symbols 与 Git，G3a 增加 `scene.mutate` 与 `scene.open/save`、G3b 增加 `resource.*` 与 `resource.import/import_status` 后当前为 18 个产品工具。

### 3.1 验收入口

```powershell
cd E:\GitHub\我的项目\godot-agent-v2-wt
D:\Dev\Python315\python.exe tests\g0_smoke.py --runs 3
```

### 3.2 构建

```powershell
cd D:\godot-master\godot-master
$env:PYTHONPATH="$env:TEMP\scons_pkg"
D:\Dev\Python315\python.exe -c "import sys; from SCons.Script import main; sys.exit(main())" `
  platform=windows target=editor accesskit=no d3d12=no `
  module_agenthost_enabled=no module_agent_enabled=yes -j6
```

必须显式关闭 v1 的 `agenthost`：v1 与 v2 都注册 `AgentHost`，同时编译会触发
`Class 'AgentHost' already exists` / `Can't register singleton 'AgentHost'`。

## 4. G1 已完成范围

G1 只做**协议与权限地基**，没有扩工具面、没有接模型：

- [x] 独立 `AgentSession`、默认会话、降档创建与 `capped`、最大 tier；
- [x] T1/T2/T3 + capability 双重可见性，`requires[]` 全满足才可见；
- [x] 确认门：`workspace.apply_patch` 非 dry-run 必须一次性 token，绑定 session/tool/args sha256，TTL 60 s；
- [x] 取消：`cancelled`，停止该会话启动的 runtime 子进程；
- [x] 软超时：`timeout` + `completed` + 已完成结果，不谎报已取消；
- [x] 同会话写串行：第二个写 `busy`；
- [x] 审计：`call_id` 可追到 session/tool/args_sha256/code/elapsed_ms/undo_seq/at_ms；
- [x] 稳定错误码补 `cancelled` / `timeout` / `busy` / `unknown_token`；
- [x] L1 原生单测 `engine/modules/agent/tests/test_agent.h`（5 组 / 108 断言，G3a 新增 `ARRAY` 与 `editor_only`）：参数收敛、能力位/可见性、token 参数摘要、tier 截断、patch 文本与解析；
- [x] L2 假服务端 `tests/g1_contract.py`（32 条）；
- [x] L3 真机探针 `tests/g1_smoke.py` + `tests/fixtures/g1-project`（79 条）。

G1 证据与已知边界见 [docs/05-g1-acceptance.md](docs/05-g1-acceptance.md)。**G1 未覆盖**：
执行中取消、60 s TTL 真实等待、legacy
`confirm=true` 去留。游戏模式 C6 已由 `tests/c6_game.py` 补齐（三档 × 20 断言，见 05 §5.1）。
`workspace.apply_patch` 的 update/delete、`base_hashes`、批量冲突与幂等重放
已由 G2 切片补上，见 [docs/06-g2-patch-acceptance.md](docs/06-g2-patch-acceptance.md)；W6 已用“第二个目标只读 → rename 失败 → 回滚第一个”真机覆盖。

## 4.1 下一步：G2

1. ~~建 L1 原生单测入口（参数收敛、能力位、token 摘要、tier 截断）~~ → 已完成：`engine/modules/agent/tests/test_agent.h`，当前 5 组 / 108 断言；
2. ~~补 `workspace.apply_patch` 的 update/delete、`base_hashes`、批量冲突~~ → 已完成，证据在 06；
3. ~~建 `specs/` 与工具契约生成器，让 `ToolDef`/错误码/文档同源~~ → 已完成：`specs/README.md`、`tools/gen-tool-specs.py`、`tools/check.py`；
4. ~~补多文件“已替换后失败”的故障注入，证明 W6 回滚~~ → 已完成，103 项 G2（patch 44 + search 13 + diagnostics 10 + CodeService 19 + Git 17）连续 3 次通过；
5. ~~实现 `workspace.search`~~ → 已完成：text/regex/symbol、include/exclude、`max_results`、`context_lines`、`cursor`，真机 12 项 + 可见性 1 项；
6. ~~Git checkpoint/restore~~ → 已完成：临时 git dir + alternates、`hash-object --no-filters`、独立 `refs/agent/checkpoints/<id>`、冲突门与 force；17 项真机，W9 由驱动独立检查暂存区。
7. ~~CodeService~~ → 已完成：只读 GDScript AST 符号索引 `workspace.symbols`，19 项真机（含目录、分页、缓存命中/失效、错误路径）；不造第二条写路径。

G2 通过前不要做完整 Workbench、不要做场景批量 mutate、不要接 MCP。

## 4.2 G3a 已完成：场景批量修改、打开/保存与节点句柄

- `scene.mutate`：`capability=scene.write`、T2、`undo=true`、`dry_run=true`、`editor_only=true`；
  一个调用对应一个 `EditorUndoRedoManager` action。
- 操作：`create` / `delete` / `set` / `reparent` / `group` / `connect`；批量先校验（类型/场景、
  属性、路径重叠、父子环、重名、组名、删除根、组与 delete 冲突）再提交；失败整体不提交。
- `create` 的 `type` 与 `scene_path` **恰好一个**；`scene_path` 只接受 `res://` 下
  `.tscn/.scn`，加载为 `PackedScene` 后 `GEN_EDIT_STATE_INSTANCE` 实例化；实例根
  `set_owner(当前场景根)`，内部子节点保持原子场景 owner；可再应用 `properties` / `groups`。
- `group` 操作：`add` / `remove` 组名 strip 后非空、数组内不重复、不能同组既加又删；
  加已存在/删不存在是幂等 no-op + `group_exists`/`group_missing` warning；
  只对实际变化登记 Undo，remove 的 undo 恢复原 `persistent`。
- 批量 delete 动态确认门：`deletes.size() >= 2 || removed_subtree > 10` 时，非 dry-run
  且未确认返回 `confirmation_required` + `reason=bulk_delete` + 阈值 + `confirm_request`；
  host 按 session+tool+args 摘要签发一次性 token，携带 `confirm_token` 重试才提交；
  同一 token 再用 `unknown_token`，60 秒过期；dry-run 永不要求确认。
- `dry_run` 只返回计划，不改节点、`undo_seq=0`；100 节点批量创建一次 undo 全回退，
  redo 恢复；删除子树报告 `removed`/`removed_subtree`（含被删节点）。
- **Undo 引用方向**：delete 用 `add_undo_reference`，create 用 `add_do_reference`。
  放反会在下一次 action 提交、redo 历史被丢弃时 `memdelete` 已经恢复的节点；
  本轮真机抓到的 100→89 事故就是这个原因，回归在 `multi_delete_confirmed_ok` 后续链路。
- `scene.open`：`scene.read`/T1/`dry_run`/`editor_only`；`path` 必填、`reload` 默认 false；
  `reload=true` 遇到未保存修改返回 `conflict`；只提交打开请求，`loading` 后靠
  `scene.query` 的 `scene_path` 轮询。
- `scene.save`：`scene.write`/T2/`dry_run`/确认门/`editor_only`；`path?`、`overwrite` 默认 false、
  `with_preview` 默认 false；保存前快照目标字节并做可写探测，失败恢复原字节；
  `save_as` 后更新编辑路径，目标已存在且非当前路径必须 `overwrite=true`。
- `scene.query` 对当前编辑场景返回真实 `scene_path`、顶层 `scene_version` 与节点 `groups`；
  实例根返回 `scene_file_path`；`include_handles=true` 给返回节点发整数节点句柄；
  `SceneNodeStore` 只存 ObjectID + 场景根 ObjectID，不持 Node 强引用。
  PackedScene 查询不返回版本，组来自 `SceneState::get_node_groups`。
- `scene.mutate` 的 `node` / `parent` 可用 `handle` / `parent_handle`；路径与句柄同时给
  `invalid_params`；已失效句柄 `stale_handle`，从未签发/跨会话 `not_found` +
  `unknown_handle`；删子树、场景切换/重载后失效，reparent/undo 不失效。
- `scene.mutate` 顶层 `base_version?`：与当前 `scene_version` 不等返回 `conflict` +
  `scene_version_mismatch`（带 `base_version`/`current_version`/`scene_path`/`fix`），
  不进入操作校验、不改场景；`0`/负数 `invalid_params`；dry-run 返回当前版本，提交后返回新版本。
  版本由 `AgentHost` 按当前场景对应的 `UndoRedo` 历史对象隔离维护，监听该历史的
  `version_changed`；不是会回退的 `UndoRedo::get_version()`。切到别的场景再切回，
  原场景版本保持，其它场景编辑不会造成当前场景的保守冲突。
- `scene.mutate` 的 `connect`：`node`/`handle` 源、`target`/`target_handle` 目标、
  `signal`/`method` 必须存在；目标方法还必须能接收信号参数（参数个数落在
  `[必填, 总数]`、双方非 NIL 类型一致、Object 要求信号声明类是方法声明类的父类）；
  重复连接 `conflict` + `already_connected`；`persistent`
  默认 true，连接/断开进同一 Undo，保存后重开保留；`persistent=false` 只建立运行期连接，
  不进场景文件（断言读磁盘 `PackedScene.get_state()`，不读同会话 tab）；源/目标与同批 delete 冲突时整批拒绝。
- 动态确认门只在 `agent_host.cpp`：工具回包 `confirmation_required` 且带 `confirm_request`
  时才签发 token；`scene.mutate` 仍保持静态 `requires_confirmation=false`。
- 真机 187 项断言 0 失败；L1 `[Agent]*` 5 组/108 断言在 `tests=yes` 构建上重跑通过。
  同一普通构建上 G1 83、G2 103、G3b 102、C6 3/3、G1 L2 32 全部 0 失败。
- 4096 句柄上限：`tests/g3_smoke.py` 在临时项目生成 4200 节点 `g3_handle_limit.tscn`
  （A/B/C 各 1400 子节点），`scene.open` 后 A、B 各 1401 节点成功，C 返回
  `too_large` + `limit=4096`；不靠 42 次 `scene.mutate` 创建，避免触发 180 s 超时。
- 证据：[docs/07-g3-scene.md](docs/07-g3-scene.md)，驱动 `tests/g3_smoke.py`，夹具
  `tests/fixtures/g3-project`（新增 `g3_instance.tscn`；`g3_handle_limit.tscn` 运行期生成）。
  本轮日志（最终二进制）：G3 `%TEMP%\g3-final-2.out`（187/0）、G3b
  `%TEMP%\g3b-final-2.out`（102/0）、G1 `%TEMP%\g1-final-2.out`（83/0）、G2
  `%TEMP%\g2-final-2.out`（103/0）、C6 `%TEMP%\c6-final-2.out`（3/3）、契约门
  `%TEMP%\v2-check-final.out`（18/12/9）、G1 L2 `%TEMP%\l2-textbytes-1.out`
  （32）、L1 `%TEMP%\l1-remaining-1.out`（5/108）；最终构建
  `%TEMP%\agent-build-final.log`（BUILD_EXIT=0，29.54 s）。

G3a 明确未覆盖：没有独立的 `scene.release` 工具（句柄随会话关闭/场景失效自动清理）；
组名只校验 strip 后非空；
动态确认门不支持客户端预先 `request_confirmation`（必须先拿到首次工具回包的 token）。
4096 上限与 `too_large` 已由预生成 4200 节点场景覆盖，不再列为未覆盖。

## 4.3 G3b 已完成：资源生命周期与异步导入

- 新工具 `resource.query` / `resource.mutate` / `resource.save` / `resource.release` / `resource.import` / `resource.import_status`；
  `resource.read`/`resource.write` 能力位；`resource.save` 有确认门，`mutate` 只改内存。
- `ResourceStore` 持 `Ref<Resource>` 强引用，句柄按会话租约；同路径同实例、同句柄；
  释放后墓碑稳定返回 `stale_handle`；从未签发返回 `not_found` +
  `data.reason=unknown_handle`。
- `ResourceImportQueue` 主线程分帧：8 个活动任务、单任务最多 256 路径、每帧 2 ms；状态 `queued/running/done/failed` 由 `resource.import_status` 轮询。
- `resource.import` 单任务路径数达到 8 时走动态确认门（`reason=bulk_import`，
  `path_threshold=8`），未确认不建任务；携带 `confirm_token` 重试才受理。
- 导入失败恢复调用前 `.import` 字节，源文件 sha256 不变；成功走引擎 `.import` 刷新。
- `scene.mutate` 支持 `OBJECT` 属性 `{"handle":N}`，按 `PROPERTY_HINT_RESOURCE_TYPE` 校验；
  已用 `MeshInstance3D.material_override` 验证创建→挂载→保存场景→重开。
- 真机 `tests/g3b_smoke.py` 102 项 0 失败（资源 stale 改动后）；同一普通构建上 G1 83、
  G2 103、G3a 187、C6 3/3 全部 0 失败。
- 证据：[docs/07-g3-scene.md](docs/07-g3-scene.md) §6，夹具 `tests/fixtures/g3b-project`。

G3b 未覆盖：`resource.mutate` 不进 Undo，落盘只走确认后的 `resource.save`。

## 5. 容易忘的坑

| 坑 | 处理 |
|---|---|
| 把 v1 的 114 个工具照搬进 v2 | 禁止；v2 目标 24 个高层工具 |
| 同时编译 v1 `agenthost` 与 v2 `agent` | 重复注册 `AgentHost`；必须 `module_agenthost_enabled=no module_agent_enabled=yes` |
| 在编辑器里直接 `scons` 重编译自身 | 不做；Windows 锁 `.exe`，外部构建 + 重启 |
| 用 `fs.write` 直接覆盖代码 | 禁止；走 `workspace.apply_patch`，带 hash/mtime 冲突检测 |
| 写场景不走 `UndoRedo` | 拒绝合并 |
| 把 GDScript 当工具热路径 | 拒绝；只在用户脚本执行工具里出现 |
| 用 `--script` + 自定义 `SceneTree` 验“当前场景” | 不成立；`EditorInterface.open_scene_from_path` 不生效，必须用真实编辑器插件 |
| 编辑器启动扫描期跑 1000 节点基准 | 会得到 40–57 ms 假尖峰；插件必须先等 `EditorFileSystem.is_scanning()` 结束 |
| 每 30 帧无条件刷新 Dock | 会制造 100 µs 级空闲帧尖峰；只在调用数变化时刷新 |
| 把 patch p99 当 G0 门槛 | G0 只约束 p50 ≤30 ms；p99 记录用于后续退化对比 |
| 只看工具数量，不看任务成功率 | v2 验收看 10 个真实任务 ≥9 成功，不看工具数 |
| 把 v1 的 4 条已知 WARN 当 PASS | 那是 v1 基线；v2 每个 WARN 必须重新解释 |

## 6. 关键路径

- v2 工作树：`E:\GitHub\我的项目\godot-agent-v2-wt`，分支 `v2`
- v1 冻结仓库：`E:\GitHub\我的项目\godot-agent-main`，tag `v1-final`
- 构建树：`D:\godot-master\godot-master`；模块 junction：
  `modules\agent` → `E:\GitHub\我的项目\godot-agent-v2-wt\engine\modules\agent`
- 引擎二进制：`bin\godot.windows.editor.x86_64.exe` 与 `.console.exe`
- G0 fixture：`tests/fixtures/g0-project`
- G0 驱动：`tests/g0_smoke.py`
- G1 L2：`tests/g1_contract.py`
- G1 fixture：`tests/fixtures/g1-project`；驱动：`tests/g1_smoke.py`
- G1 证据：`docs/05-g1-acceptance.md`
- G2 驱动：`tests/g2_smoke.py`；夹具：`tests/fixtures/g2-project`；证据：`docs/06-g2-patch-acceptance.md`
- G3a 驱动：`tests/g3_smoke.py`；夹具：`tests/fixtures/g3-project`；证据：`docs/07-g3-scene.md`
- G3b 驱动：`tests/g3b_smoke.py`；夹具：`tests/fixtures/g3b-project`；证据：`docs/07-g3-scene.md` §6
- C6 驱动：`tests/c6_game.py`；夹具：`tests/fixtures/g1-project/c6_game.gd` / `c6_game.tscn`；证据：`docs/05-g1-acceptance.md` §5.1
- GitHub：`https://github.com/haijiawe/godot-agent`

## 7. 下一步的唯一动作

G3a 场景批量修改/打开保存/节点句柄（含 4096 上限）/版本乐观并发（按 `UndoRedo` 历史隔离）/信号连接
（含参数签名校验）/节点组/场景实例化/批量 delete 动态确认门，以及 G3b 资源生命周期/
异步导入（含 8 路径批量导入确认门）已完成（187 / 102 项真机；节点与资源 `stale_handle`
已覆盖；同一普通构建上 G1/G2/G3b/C6、G1 L2 全绿；L1 在 `tests=yes` 构建上 5 组/108 断言
通过）。G0 已在最终二进制上连续 3 轮 10/10：1 MB patch p50 `16.044 / 19.583 / 19.597 ms`，
1000 节点热查询 p50 `3.330 / 4.603 / 3.567 ms`（日志 `%TEMP%\g0-final-10.out`）；
4096 句柄上限与 patch 门限均已收口；同一最终二进制复跑 G3 187、G3b 102、G1 83、
G2 103、C6 3/3、契约门 18/12/9 全绿（日志 `%TEMP%\g3-final-2.out`、
`g3b-final-2.out`、`g1-final-2.out`、`g2-final-2.out`、`c6-final-2.out`、
`v2-check-final.out`）。下一步不再做性能专项，只处理新发现的真实回归；
每次改动仍按同一套 G0/G1/G2/G3/C6 回归并附日志。
不再在 G1/G2 工具面上加新功能。
任何新工具都要先改 `specs/tools/*.toml` 并跑生成器；任何“通过”都要附命令、通过数和原始日志路径。

