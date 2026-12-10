# G224：staged diagnostics

> 状态：已实现并验收；`workspace.diagnostics` 现在解析当前会话的 staged overlay，而不是磁盘旧文件。

## 1. 问题

G223 让 `workspace.read mode=file/bytes` 和 `workspace.search` 读 overlay，但 agent 修脚本后常用 `workspace.diagnostics` 复核语法。该工具仍从磁盘读 `TextFile`，所以：

- 暂存的新脚本在磁盘上还没有，诊断直接 `io_error`；
- 暂存修改的脚本诊断的是旧内容，agent 会以为补丁没生效；
- 暂存删除的脚本仍能被诊断。

G224 只修这条文本诊断路径，不动 GDScript 编辑器自身的实时分析。

## 2. 实现

`workspace/diagnostics.cpp`：

- 每个 `paths` 解析后先查 `AgentHost::get_staged_text(session_id, logical)`：
  - 暂存删除：返回 `not_found`，`data.path` + `data.staged=true`；
  - 暂存修改/新建：用 overlay 文本和 BOM 填入 `TextFile`，不再读磁盘；
  - 无 overlay：走原 `read_text_file()`；
- `data.staged_paths` 汇总本次从 overlay 读取的文件；
- 每条 `diagnostics[]` 增加 `staged=true`，调用方可区分“这条错误来自尚未应用的文本”；
- 解析、`GDScriptAnalyzer`、警告收集逻辑保持不变。

## 3. 验证

构建：

```text
scons platform=windows target=editor accesskit=no d3d12=no \
  module_agenthost_enabled=no module_agent_enabled=yes -j6
EXIT=0
```

G200 `review_diff` 新增：

- `review_diagnostics_sees_staged`：patch 完成后直接调 `workspace.diagnostics` 指向 `res://main.gd`，返回的 `staged_paths` 包含该文件；此时磁盘仍未写入，原有 `review_staged_disk_unchanged` 仍 PASS。
- G200 全部 `G200_FAILURES=0`。

回归：

- G126 repair / budget：PASS；
- G223 的 bytes/search/审批文案回归保留；
- `tools/check.py`：`123 tools, 12 capabilities, 173 Python files`，`checks: OK`。

## 4. 边界

1. `workspace.symbols` 在 G224 时仍走磁盘 + mtime 缓存；G225 已改为 overlay 优先，见 `233-g225-staged-symbols.md`。
2. `script.run`、场景运行、测试仍执行磁盘文件。
3. `workspace.read mode=tree` 的目录 size 在 G224 时仍来自磁盘；G226 已改为 overlay 优先，见 `234-g226-staged-tree.md`。
4. 本地编辑器 GDScript 编辑器的实时分析不受影响。

## 5. 变更文件

- `engine/modules/agent/workspace/diagnostics.cpp`
- `tests/fixtures/g126-project/addons/g126_probe/plugin.gd`
- `tests/g126_plan_repair.py`
- 本文件、`docs/206`、`docs/231`、`docs/INDEX.md`
