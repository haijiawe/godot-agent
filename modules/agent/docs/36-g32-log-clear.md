# G32 编辑器日志清空

> 目标：补 v1/v2 日志域缺口；只清进程内日志尾部，不新增低层工具。
> 结论：新增 `logs.clear`（T2 / `editor.control` / editor-only / dry-run），真机 21/0；同构建 G18 31/0、G1 L3 83/0、G2 103/0、G3 187/0、G30 26/0、G31 35/0。

## 1. 契约

`logs.clear` 没有业务参数，只有工具层信封：

| 字段 | 类型 | 说明 |
|---|---|---|
| `dry_run` | bool | 工具层参数；只计算将清空多少行，不改 live 缓冲 |

返回：

| 字段 | 说明 |
|---|---|
| `cleared` | 非 dry-run 为 `true`；dry-run 为 `false` |
| `cleared_count` | 清空前的行数；dry-run 是“将会清空”的行数 |
| `oldest_seq_before` | 清空前最旧序号；空缓冲时等于 `next_seq` |
| `oldest_seq` | 清空后最旧序号；清空后等于 `next_seq` |
| `next_seq` | 下一个将分配的序号，**不因清空回退** |
| `dry_run` / `would_clear` | 仅 dry-run 返回；`would_clear` 在缓冲为空时为 `false` |

关键语义：

- `next_seq` 不重置。清空后 `oldest_seq == next_seq`，旧 `since_seq` 游标不会把已清空的行重新读出来，也不会因为序号回到 1 而让增量轮询误判；
- 清空只影响 `AgentLog` 的内存环形缓冲，不删 `user://logs/godot.log`；`logs.file` 仍按文件读取；
- 第二次清空返回 `cleared_count=0`，`next_seq` 不变；
- dry-run 不改 live 缓冲，不写 `UndoRedo`，不改 `scene_version`；
- 日志不是场景/资源状态，不进撤销栈。

## 2. 实现

| 文件 | 改动 |
|---|---|
| `engine/modules/agent/logs/agent_log.h/.cpp` | `AgentLog::clear(bool p_dry_run)`；mutex 下快照 `cleared_count` / `oldest_seq_before` / `next_seq`，非 dry-run 清空 `entries` |
| `engine/modules/agent/logs/log_tools.h/.cpp` | `tool_logs_clear`；dry-run 追加 `dry_run` 与 `would_clear` |
| `specs/tools/logs.toml` | 新增 `logs.clear`，capability `editor.control`，tier `T2`，`dry_run=true`，`editor_only=true` |
| `engine/modules/agent/register_tools.cpp` | 由 `tools/gen-tool-specs.py` 重新生成，54 个工具 |

## 3. 验收

`tests/g32_log_clear.py` 复用 G18 夹具，等待 `G18_ERROR_MARKER` 后执行：

1. 工具面 54 个，`logs.clear` 可见；
2. 非空缓冲的 dry-run 返回 `dry_run=true`、`would_clear=true`，live 行数不减少；
3. 实际清空后 `cleared=true`、`cleared_count` 覆盖清空前行数、`next_seq` 不回退；
4. 清空后 `total_lines=0`、`returned=0`、`oldest_seq==next_seq`；
5. 用清空前的旧游标查询，返回 0 行；
6. 第二次清空 `cleared_count=0`，`next_seq` 不变；
7. 空缓冲 dry-run 的 `would_clear=false`。

结果：

| 项 | 结果 |
|---|---|
| `tests/g32_log_clear.py` | **21 passed, 0 failed**（`%TEMP%\g32-test-3.out`） |
| `tests/g18_logs.py` | 31/0（`%TEMP%\g32-g18b.out`） |
| `tests/g1_smoke.py`（L3） | 83/0（`%TEMP%\g32-g1-l3.out`） |
| `tests/g2_smoke.py` | 103/0（`%TEMP%\g32-g2.out`） |
| `tests/g3_smoke.py` | 187/0（`%TEMP%\g32-g3.out`） |
| `tests/g30_animation_transition_endpoints.py` | 26/0（`%TEMP%\g32-g30.out`） |
| `tests/g31_tilemap_random_fill.py` | 35/0（`%TEMP%\g32-g31.out`） |
| `tools/check.py` | 54 tools / 12 capabilities / 39 Python files，OK |

构建：`%TEMP%\g32-build-2.log`，增量 24.08 s。

## 4. 边界

- 只清编辑器进程内环形缓冲，不是日志文件轮转，也不做跨进程聚合；
- 不提供实时订阅/推送，外部仍需轮询 `logs.query since_seq`；
- 清空不重置序号，因此长期运行后 `since_seq` 会继续增长；这是为了增量轮询安全，不是遗漏；
- 清空不触发 `UndoRedo`，日志状态不可撤销。

## 5. 计数

- 二进制/契约：**54 tools / 12 capabilities**；
- G1 契约探针：默认 56（含 2 个 contract-probe 工具）、只读 23、写档 44、危险档 56；
- G2：`product_tool_count=54`；
- G3：写档 43、危险档 43、只读 23；
- Python 文件：**39**（新增 `tests/g32_log_clear.py`）。
