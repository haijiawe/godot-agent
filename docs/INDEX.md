# 文档地图

| 编号 | 文件 | 一句话 |
|---|---|---|
| 00 | [00-plan.md](00-plan.md) | v2 从零重构：原生 C++ Agent、目标 24 个高层工具、游戏命令桥、性能预算与 G0–G7 |
| 01 | [01-g0-contracts.md](01-g0-contracts.md) | G0 的模块边界、Tool ABI、5 个工具契约、验收与性能预算 |
| 02 | [02-functional-spec.md](02-functional-spec.md) | 按职能域拆的完整功能规格：状态归属、接口、不变量、失败模式 |
| 03 | [03-quality-gates.md](03-quality-gates.md) | 测试分层、按域验收矩阵、性能口径、阶段门与 RACI |
| 04 | [04-g0-acceptance.md](04-g0-acceptance.md) | G0 真机验收证据：10 项契约、三轮性能、无头与帧、已知边界 |
| 05 | [05-g1-acceptance.md](05-g1-acceptance.md) | G1 内核验收：会话/能力位/确认门/取消/超时/审计，L1 5 组 / 108 断言 + L2 32 + L3 79、C6 游戏进程三档、G0 回归与已知边界 |
| 06 | [06-g2-patch-acceptance.md](06-g2-patch-acceptance.md) | G2 工作区切片验收：patch update/delete、base_hashes、批量原子性、幂等重放 + search + diagnostics + CodeService 符号索引 + Git checkpoint/restore，103 项真机 |
| 07 | [07-g3-scene.md](07-g3-scene.md) | G3a 场景/节点句柄（含 4096 上限）/版本/信号/组/实例 187 项 + G3b 资源/导入 102 项真机：`scene.mutate/open/save`、节点句柄租约与 `stale_handle`、按 `UndoRedo` 历史隔离的 `scene_version/base_version` 乐观并发、信号 `connect` 与参数签名校验/持久化、节点组、PackedScene 实例化、批量 delete 动态确认门、`resource.query/mutate/save/release/import/import_status`、资源句柄租约、挂载/保存/重开、异步导入（含 8 路径批量导入确认门）与 S8 |
| — | [../specs/README.md](../specs/README.md) | 工具与能力位的机器可读契约；`register_tools.cpp` 由它生成 |
