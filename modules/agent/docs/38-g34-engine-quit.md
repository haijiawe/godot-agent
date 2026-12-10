# G34 `engine.quit` 进程退出

> 状态：已实现并真机验收。工具面 **55 个产品工具 / 12 个能力位**；本文只记录
> `engine.quit` 的契约、边界与证据。

## 1. 契约

| 项 | 值 |
|---|---|
| 工具 | `engine.quit` |
| 能力位 | `runtime.control` |
| 层级 | T3（只有危险档可见） |
| 线程 | main |
| 进程 | 编辑器与游戏进程都可用；不设 `editor_only` |
| dry-run | 支持 |
| 确认门 | `requires_confirmation = true`；未确认返回 `confirmation_required` |
| 参数 | `exit_code`：int，默认 `0`，范围 `0..255` |
| 返回 | `exit_code`、`pid`；dry-run 额外 `would_quit`；真实退出 `quitting` |

退出是最后手段：不进 `UndoRedo`、没有回滚，未保存的编辑器状态会一起丢失。
工具本身不再二次询问，确认门由 dispatcher 统一处理；外部桥可传 `confirm=true`。

## 2. 行为

- `dry_run=true`：只报告 `would_quit` / `exit_code` / `pid`，进程继续运行。
- 未确认：返回 `confirmation_required`，`data.tool == "engine.quit"`，进程继续运行。
- `exit_code` 越界：`invalid_params`，进程继续运行。
- 已确认：调用 `SceneTree::quit(exit_code)`。`quit()` 只把退出排进主循环，
  本次回包通常还能写出，但客户端不能依赖收到回包；进程退出码是权威判据。

## 3. 真机证据

| 项 | 结果 |
|---|---|
| `tests/g34_engine_quit.py` | **16/0**；`%TEMP%\g34-test-1.out` |
| G1 L3 契约探针 | 83/0；默认档 57（含 2 个 probe）、只读 23、写档 44、危险档 57；`%TEMP%\g34-g1-l3b.out` |
| G2 工作区 | 103/0；`product_tool_count=55`；`%TEMP%\g34-g2.out` |
| G3a 场景 | 187/0；`%TEMP%\g34-g3.out` |
| C6 游戏危险档 | PASS；25 个工具，`engine.quit` 在游戏进程可见；`%TEMP%\g34-c6b.out` |
| G20 engine 域 | 51/0；`%TEMP%\g34-g20.out` |
| G15 tilemap/gridmap | 113/0；`%TEMP%\g34-g15.out` |
| G33 GridMap 随机填充 | 29/0；`%TEMP%\g34-g33.out` |
| G11 50 节点工作流 | 44/0；`%TEMP%\g34-g11.out` |

G34 测试自己持有引擎实例：先验证 dry-run、确认门与越界参数，再用
`confirm=true` 真实退出，并等待进程返回请求的 `exit_code=7`。
测试不依赖退出回包是否到达。

## 4. 计数

| 项 | 值 |
|---|---|
| 二进制 / 契约 | **55 tools / 12 capabilities** |
| `tools/check.py` | 55 tools / 12 capabilities / 41 Python files |
| `tools/gen-tool-specs.py --check` | OK，55 tools |
| G1 默认档 | 57（含 2 个 probe 工具） |
| G1 只读 / 写档 / 危险档 | 23 / 44 / 57 |
| C6 游戏只读 / 写档 / 危险档 | 12 / 17 / 25 |
| 构建 | `%TEMP%\g34-build.log`，增量 15.55 s |

## 5. 未覆盖

- 进程设置（窗口、渲染、音频驱动等启动参数）仍未覆盖。
- 退出前自动保存、保存提示、取消退出不在工具范围内；调用方需要先自行保存。
