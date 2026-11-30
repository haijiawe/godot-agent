# 03 · 质量闸门与实施分工

> 状态：**G0 最终二进制连续 3 轮 10/10（1 MB patch p50 16.044 / 19.583 / 19.597 ms；1000 节点热查询 p50 3.330 / 4.603 / 3.567 ms；日志 `%TEMP%\g0-final-10.out`）；G1 内核已实现并验收（L1 原生单测 5 组 / 108 断言 + L2 假服务端 32 + L3 真机 83）；G2 patch 边界、`workspace.search`、`workspace.diagnostics`、CodeService 符号索引与 Git 检查点切片 103 项通过（含 W6 回滚、W9 与符号缓存）；C6 游戏进程 3 档 × 20 断言连续 3 次通过；G3a 场景批量修改/Undo/Redo、`scene.open/save`、节点句柄（含 4096 上限）、按 `UndoRedo` 历史隔离的 `scene_version/base_version`、信号连接与参数签名校验、节点组与场景实例化 187 项通过；G3b 资源句柄/属性/保存/挂载与异步导入（含 8 路径批量导入确认门）102 项通过；工具契约生成器已建（18 工具）**。本文把 [02-functional-spec.md](02-functional-spec.md) 的职责
> 变成可执行的验收、分工和阶段门。代码没跑过就不能写“通过”；测试替身通过不等于真机通过。

## 1. 测试分层

| 层 | 依赖 | 跑什么 | 何时跑 | 失败含义 |
|---|---|---|---|---|
| L0 静态 | 无 | `tools/check.py`（契约生成物 + Python 语法）、编译 | 每次提交 | 代码/契约漂移 |
| L1 单测 | `tests=yes` 测试二进制 | `engine/modules/agent/tests/` 纯逻辑：参数收敛、能力位、摘要、patch | 每次提交 | 逻辑错误 |
| L2 假服务端 | 无引擎 | ABI、能力位、错误码、确认门、取消 | 每次提交/改协议 | 契约错误 |
| L3 真机 | 真引擎 | 工具可见性、场景/资源/Undo、Runtime | 每阶段/合并前 | 集成错误 |
| L4 任务 | 真引擎 + 模型 | 10 个真实开发任务 | G5 起 | 产品能力不足 |
| L5 性能 | 真机 | dispatch/RTT/帧/patch/内存 | 每阶段 | 退化/预算超限 |

规则：

- L0/L1/L2 必须能在没有显示器、没有 API key 的机器上跑；
- L3 必须用真实引擎二进制，不能用 mock 代替“真机通过”；
- L4 的判据由脚本走 RPC 独立核对，不看模型自述；
- L5 必须保留修改前基线和原始样本；样本不足不报精确分位数。

## 2. 按职能域的验收矩阵

矩阵用例按域归属阶段执行；G0 只要求 [01-g0-contracts.md](01-g0-contracts.md) §4 的 10 项。
其余行在对应域落地时补跑，不能因为“代码里已经有函数”就跳过。

### 2.1 Core / 能力位

| 编号 | 用例 | 期望 |
|---|---|---|
| C1 | 只读档调用写工具 | 工具不可见；直接调用 `not_visible` |
| C2 | 写档调用危险工具 | 不可见；不能靠猜名字绕过 |
| C3 | 同一会话两个写事务 | 第二个 `busy`，不并行提交 |
| C4 | 取消后 200 ms | 不再有新工具开始 |
| C5 | 模块退出 | 无游戏子进程、无析构崩溃 |
| C6 | 游戏进程模式 | 3 档 × 20 断言：`mode=="game"`、`editor.*` 不可见、工具面按档位可见、不崩溃；`tests/c6_game.py` |

### 2.2 Tooling / ABI

| 编号 | 用例 | 期望 |
|---|---|---|
| T1 | 未知参数 | `invalid_params` + `param` |
| T2 | 类型错误 | 不隐式转换；给 `expected/got` |
| T3 | dry-run 写工具 | 文件 sha/场景节点数/进程列表不变 |
| T4 | 确认门重复使用 | 第二次 `unknown`，不产生第二次写 |
| T5 | 工具异常 | `internal`，不泄露堆栈 |
| T6 | 审计 | 可按 `call_id` 追到结果/undo_seq |

### 2.3 Workspace / Code

| 编号 | 用例 | 期望 |
|---|---|---|
| W1 | 读 `res://` / 裸相对路径 | 成功；`..` 逃逸拒绝 |
| W2 | 二进制/非 UTF-8 | `decode_failed`，不猜编码 |
| W3 | 1 MB 文本 patch | ≤30 ms（不含 flush；G0 无通用 fsync） |
| W4 | 外部改一个字节 | 整批 `conflict`，不写 |
| W5 | 同一 patch 第二次 | `already_applied`，sha 不变 |
| W6 | 多文件中途替换失败 | 已写文件恢复，整批失败 |
| W7 | 非法 Diff 上下文 | `invalid_patch`，不模糊匹配 |
| W8 | GDScript 语法错误 | 行列准确，不执行脚本 |
| W9 | Git 检查点 | 不改用户暂存区；恢复不覆盖冲突 |
| W10 | `workspace.symbols` | AST 符号含类/函数/变量/信号/常量/枚举/嵌套类；行列准确 |
| W11 | 符号缓存 | 二次查询 `cached_files=1`、`parsed_files=0`；写文件后失效重解析 |

### 2.4 Scene / Resource

| 编号 | 用例 | 期望 |
|---|---|---|
| S1 | 查询 1000 节点（热缓存） | p50 ≤5 ms / p99 ≤8 ms |
| S2 | `scene_path` 查询 | 不切换当前场景，不产生句柄 |
| S3 | 100 节点批量创建 | 一次 undo 全部回退（**G3a 已通过**） |
| S4 | 删除父节点后旧句柄 | `stale_handle`，不崩溃（**G3a 已通过**；资源句柄 G3b 已通过） |
| S5 | dry-run mutate | 节点数/属性不变（**G3a 已通过**） |
| S6 | 资源创建→挂载→保存→重开 | 引用仍有效（**G3b 已通过**） |
| S7 | 同路径两次 load | 会话内同一实例（**G3b 已通过**） |
| S8 | 导入失败 | 原资源 sha 不变、旧 `.import` 保留（**G3b 已通过**） |
| S9 | 100 次属性读写 | 无实例泄漏（**G3b 已通过 100 次写不增长 handle**） |

### 2.5 Editor / Runtime

| 编号 | 用例 | 期望 |
|---|---|---|
| E1 | 切屏/选中/命令 | 独立快照读到一致状态 |
| E2 | 连续 UI 操作 | 用户撤销栈不被污染 |
| E3 | headless 截图/菜单 | `unsupported`，不伪造 |
| R1 | 启动 3 次 | 无孤儿进程，端口/文件锁释放 |
| R2 | 超时 | 进程树被杀，`exit_code` 可读 |
| R3 | ready marker | 命中后 `status=ready` |
| R4 | 截图 | 真窗口非空，headless `unsupported` |
| R5 | 未注册游戏命令 | `not_found`，不反射 |
| R6 | 冻结时间 | `elapsed` 不变，`frame_count` 增长 |

### 2.6 LLM / Workbench

| 编号 | 用例 | 期望 |
|---|---|---|
| L1 | 未授权工具 | 模型看不到；调用 `not_visible` |
| L2 | 工具参数错误 | 模型收到 `fix`，能自我修正 |
| L3 | 同一错误两次 | 第二次换策略；不无限重试 |
| L4 | 取消 | 不再发请求；已发请求可中止 |
| L5 | 密钥 | 日志/结果/提交中不出现 |
| U1 | 流式输出 | 主线程 ≤1 ms/帧 |
| U2 | 10k 行轨迹 | 分页/虚拟化，不卡死 |
| U3 | 关闭面板 | agent/任务继续，不丢状态 |
| U4 | Diff 接受/拒绝 | 结果反映到下一次快照 |

## 3. 性能测量口径

每次性能结论必须写全：

```text
指标：dispatch latency / RTT / idle frame / patch / scene query / memory
样本：warmup N，measure M，重复 K 轮
环境：CPU/内存/OS/引擎 commit/构建类型/是否 headless
数据：文件大小、节点数、patch 行数、并发数
取值：p50/p95/p99/max；是否含网络/磁盘 fsync
基线：修改前 commit + 原始结果路径
```

G0 预算（见 01 §5）：

- dispatch p50 ≤30 µs / p99 ≤150 µs；
- runtime 本地端点 RTT p99 ≤20 ms（G0 单帧轮询，无外部协议；不含截图 PNG 编码/落盘）；
- idle p50 ≤20 µs / max ≤100 µs；
- 1 MB patch p50 ≤30 ms；
- scene 1000 节点热缓存 p50 ≤5 ms / p99 ≤8 ms；冷加载单列，不混入热缓存分布。

注意：

- `elapsed_ms` 是墙钟，不等于 CPU 时间；报告要区分；
- patch 计时默认不含 flush（Godot 4.8 无通用 fsync），但必须单独报告落盘耗时；
- 截图耗时用 `capture_p99_us` 单列，不混入 RTT；
- 空闲帧开销用“无 agent 流量”与“有 dock 但空闲”两组对比；
- 内存用进程 RSS + 模块分配统计；不把单次采样叫峰值；
- 优化必须同时复核正确性和边界，不能靠少做事/降精度。

## 4. 每次改动的 Definition of Done

### 4.1 文档/契约改动

- 相关 00/01/02/03 不矛盾；
- 新增/修改工具先改 `specs/tools/*.toml`，再跑 `tools/gen-tool-specs.py`；
  `register_tools.cpp` 是生成物，不手改；
- 旧名称/旧数字全部清理（用 grep 查）。

### 4.2 代码改动

- 编译通过（目标构建树、正确补丁）；
- 对应 L1/L2 测试通过；
- 涉及场景/资源/运行时，补 L3 真机用例；
- 性能敏感路径有前后数字；
- 无新增未登记依赖、无硬编码绝对路径、无密钥；
- 失败路径有测试，不只测 happy path。

### 4.3 交付证据

| 结论 | 必须附 |
|---|---|
| “编译通过” | 构建命令、构建树、退出码 |
| “测试通过” | 套件名、通过/失败数、已知 WARN |
| “真机通过” | 引擎路径/commit、启动模式、关键日志 |
| “性能达标” | 口径、样本、原始结果 |
| “修好了” | 复现用例、修复点、回归结果 |
| “外部阻塞” | 缺失条件、已完成替代验证、接续步骤 |

## 5. 阶段门

| 阶段 | 入口 | 出口证据 | 不通过时 |
|---|---|---|---|
| G0 | 01 契约冻结 | 01 §4 的 10 项 + 性能原始数据 | 不扩工具面 |
| G1 | G0 通过 | 能力位/确认/错误码/取消 L1 5 组 108 断言 + L2 假服务端 32 + L3 真机契约（05） | 不接模型 |
| G2 | G1 通过 | patch 冲突/回滚/诊断/CodeService 符号索引/Git 检查点 + search 过滤/分页 + `tools/check.py` 契约门；103 项真机 | 不做场景批量 |
| G3 | G2 通过 | 场景/资源 Undo 回归 + 句柄失效 + 版本冲突（按历史隔离）+ 信号连接/签名 + 节点组/实例化 + 批量 delete / 批量导入动态确认门；**G3a 场景/节点句柄/版本/信号/组/实例 187 项 + G3b 资源/导入 102 项已过** | 不做游戏控制 |
| G4 | G3 通过 | 游戏模式/收尸/命令桥 | 不做完整 Workbench |
| G5 | G4 通过 | 10 个真实任务 ≥9 + 独立证据 | 不发布 |
| G6 | G5 通过 | UI 帧预算 + Diff 接受/拒绝 | 不接外部 |
| G7 | G6 通过 | 外部客户端/打包/基准 | 不宣称 v2 完成 |

任何阶段不得用“工具数量”替代“任务成功率”。

## 6. 职能分工（RACI）

| 职能 | 负责（R） | 必须咨询（C） | 验收（A） | 知会（I） |
|---|---|---|---|---|
| Core/能力位 | Core owner | Tooling/Security | Tech lead | 全体 |
| Tooling/ABI | Tooling owner | 各域 owner | Core owner | 全体 |
| Workspace/Code | Workspace owner | Tooling/Scene | Tech lead | LLM owner |
| Scene/Resource | Scene owner | Tooling/Undo | Tech lead | Workspace owner |
| Editor/Runtime | Runtime owner | Core/Scene | Tech lead | UI owner |
| LLM/Context | LLM owner | Tooling/Security | Product owner | 全体 |
| Workbench/UI | UI owner | LLM/Core | Product owner | 全体 |
| Protocol/External | Protocol owner | Tooling/Core | Tech lead | Rust owner |
| Quality/Release | QA owner | 全体 | Tech lead | 全体 |

小团队可以一人兼多职，但**验收人不能是同一改动的唯一实现者**；至少做一次独立复核。

## 7. 风险登记

| 风险 | 影响 | 早期信号 | 缓解 |
|---|---|---|---|
| C++ 模块与引擎版本漂移 | 编译/崩溃 | 上游 API 变更 | 固定 commit + patch + 编译门 |
| 主线程被长任务阻塞 | 编辑器卡死 | 帧时间飙升 | 异步任务/进度事件/超时 |
| 文件覆盖用户改动 | 数据丢失 | 冲突未检测 | hash/mtime + 原子替换 + 备份 |
| 场景改动绕过 Undo | 用户无法回退 | undo 栈缺步骤 | 统一 Undo 接缝 + 负向测试 |
| 进程孤儿 | 端口/文件锁 | 重复启动失败 | run_id 注册 + 退出清理 + 进程树 kill |
| 模型滥用危险工具 | 安全事故 | 未授权工具可见 | 能力位 + 确认门 + 默认只读 |
| 上下文膨胀 | 质量下降/成本 | token 飙升 | 工具结果裁剪 + 摘要 + 分页 |
| UI 卡顿 | 体验差 | 刷新整块重建 | 快照 + 序列号 + 增量 |
| 测试只测 happy path | 上线回归 | 失败路径无用例 | 每域负向矩阵 |
| 文档与代码漂移 | 接手指错 | 名称/数字不一致 | 文档门 + grep + 阶段审计 |

## 8. 必须补的 ADR

实现前至少补以下决策记录（一页一篇）：

1. 为什么 v2 用 orphan 分支而不是新仓库；
2. 为什么核心仍是 C++ 模块，Rust 只做侧车；
3. 为什么内部 ABI 不用 JSON；
4. 能力位命名与继承规则；
5. Runtime 进程模型与收尸策略；
6. 游戏命令桥的注册 API 与权限边界；
7. 文件 patch 的原子性与备份策略；
8. 场景句柄租约与失效策略；
9. 外部协议是否兼容 v1；
10. 截图/日志保留周期与磁盘上限。

## 9. 交接格式

每次阶段结束，在 `HANDOFF.md` 更新：

```text
阶段：G?
状态：done / partial / blocked-external / failed
完成：...
证据：命令 + 结果 + 路径
未完成：...
阻塞：缺少什么、下一步
风险：...
```

不要把“计划”“正在做”“已验证”混在一行；不要用“基本完成”。
