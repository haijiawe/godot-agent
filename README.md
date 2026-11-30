# Godot Agent v2

Godot 4.8 编辑器内的原生 Agent 工作台。目标不是继续堆 v1 的 114 个低层工具，而是从零做一条可验证的开发闭环：

```text
理解项目 -> 计划 -> 改代码 -> 诊断 -> 运行 -> 看日志/截图 -> 修复
```

- 核心：C++ 引擎模块（原生 UI、工具执行、场景/资源、LLM 本地循环）
- 可选：Rust 控制面（MCP / 多模型 / 外部 agent）
- 工程工具：Python（生成器、检查、打包、真机测试）
- 用户项目：GDScript / C# / shader，不作为 agent 热路径

当前状态：**G0 最终二进制连续 3 轮 10/10**（1 MB patch p50 `16.044 / 19.583 / 19.597 ms`，1000 节点热查询 p50 `3.330 / 4.603 / 3.567 ms`，日志 `%TEMP%\g0-final-10.out`，详见 [HANDOFF.md](HANDOFF.md)）；**G1 内核（会话/能力位/确认门/取消/超时/审计）已实现并验收**（L1 原生单测 5 组 / 108 断言、L2 假服务端 32 条、L3 真机 83 条）。**G2 已实现 patch、search、diagnostics、CodeService 符号索引与 Git 检查点**：`workspace.apply_patch` 的 update/delete、`base_hashes`、批量原子性、幂等重放与 W6 回滚，`workspace.search` 的 text/regex/symbol、include/exclude、上下文与游标分页，`workspace.diagnostics` 的 10 项诊断，`workspace.symbols` 的 AST 符号索引、过滤、分页与缓存，以及 `git.checkpoint/restore` 的 17 项检查，共 103 项真机连续 3 次通过（`docs/06-g2-patch-acceptance.md`）。**C6 游戏进程也已补齐**：`tests/c6_game.py` 在无 `--editor` 的游戏进程跑只读/写档/危险档三档，每档 20 项断言，连续 3 次 3/3（`docs/05-g1-acceptance.md` §5.1）。**G3a 场景切片已通过**：`scene.mutate` 的 create/delete/set/reparent/connect、dry-run、批量原子校验与单 action Undo/Redo，以及 `scene.open` / `scene.save` 的打开、保存、save-as、只读/覆盖保护与 `scene_path` 回读，**节点句柄租约与独立 `stale_handle` 错误码**，**`scene_version`/`base_version` 乐观并发校验**（按 `UndoRedo` 历史隔离，冲突返回 `conflict` + `scene_version_mismatch`，不改场景），**信号连接、参数签名校验与持久化**（重复连接 `conflict`，undo 断开、redo 恢复），**节点组**（create 带组、group 增删、undo/redo 与保存重开），**PackedScene 实例化**（`type | scene_path` 恰好一个，保留实例边界），以及**批量 delete 动态确认门**（2 个删除操作或 10 个节点触发 `confirmation_required`，一次性 token），187 项真机；**G3b 资源生命周期与导入已通过**：`resource.query/mutate/save/release` 的会话句柄租约、强引用、创建/改属性、保存、挂到场景并重开，以及 `resource.import/import_status` 的异步队列、8 路径批量导入确认门、失败恢复与 S8，102 项真机（`docs/07-g3-scene.md`）。工具注册表已由 [specs/](specs/README.md) 生成，当前 18 个工具 / 12 个能力位，`python tools/check.py` 可无引擎校验契约与 Python 语法。完整计划见 [docs/00-plan.md](docs/00-plan.md)，G0 工具契约见 [docs/01-g0-contracts.md](docs/01-g0-contracts.md)，按职能拆分的实现规格见 [docs/02-functional-spec.md](docs/02-functional-spec.md) 和 [docs/03-quality-gates.md](docs/03-quality-gates.md)，验收证据见 [docs/04-g0-acceptance.md](docs/04-g0-acceptance.md)、[docs/05-g1-acceptance.md](docs/05-g1-acceptance.md)、[docs/06-g2-patch-acceptance.md](docs/06-g2-patch-acceptance.md) 与 [docs/07-g3-scene.md](docs/07-g3-scene.md)，接手先读 [HANDOFF.md](HANDOFF.md)。
