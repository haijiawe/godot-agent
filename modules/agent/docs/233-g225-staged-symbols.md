# G225：staged symbols

> 状态：已实现并验收；`workspace.symbols` 现在优先解析当前会话的 staged overlay，而不是磁盘旧文件或旧缓存。

## 1. 问题

G224 之后，`workspace.read`、`workspace.search`、`workspace.diagnostics` 和审阅 diff 都能看到暂存内容，但 `workspace.symbols` 仍走磁盘文件与 mtime 缓存：

- 暂存新建的 `.gd` 在磁盘上不存在，项目级符号查询找不到它；
- 暂存修改的 `.gd` 仍返回旧符号、旧行号；
- 暂存删除的 `.gd` 仍可能出现在结果里；
- agent 在应用前按符号定位补丁位置时，会被旧行号带偏。

G225 只把符号查询的读取面接到 overlay，不改变符号解析器、缓存结构和工具参数。

## 2. 实现

`engine/modules/agent/workspace/code_service.cpp`：

- 新增局部 `append_staged_gd()`：
  - 读取 `AgentHost::list_staged_files(session_id)`；
  - 只收 `res://`、`after_exists=true`、扩展名为 `.gd` 的暂存档；
  - 复用 `is_selected()` 的 include/exclude，跳过 `.godot/`、`.git/`；
  - 项目级查询（`paths` 为空）与显式目录查询（如 `paths=["res://addons"]`）都会补入暂存新建文件；
  - 仍受 `SYMBOL_MAX_FILES=2000` 上限约束。
- 显式文件路径：
  - 先查 `get_staged_text()`；
  - 暂存新建/修改即使磁盘不存在也接受；
  - 暂存删除返回 `not_found`，`data.staged=true`，不再回退磁盘。
- 查询循环：
  - 每个文件先查 overlay；
  - 暂存删除跳过并计 `skipped_missing`；
  - 暂存修改/新建用 overlay 文本和 BOM 直接 `parse_symbols()`，绕过 mtime 缓存；
  - `data.staged_paths` 汇总本次从 overlay 解析的文件；
  - 每个命中的 symbol 增加 `staged=true`，调用方可区分“这个符号来自尚未应用的文本”。

磁盘文件、无 overlay 的文件仍走原缓存路径；应用后 mtime 变化会让缓存自然失效。

## 3. 验证

构建：

```text
scons platform=windows target=editor accesskit=no d3d12=no \
  module_agenthost_enabled=no module_agent_enabled=yes -j6
EXIT=0
```

G200 `review_diff` 新增：

- `review_symbols_sees_staged`：补丁后查询 `res://main.gd` 的 `_ready`，`staged_paths` 包含该文件，且行号比磁盘原文多 1；
- `review_symbols_new_staged`：通过带确认令牌的 `workspace.apply_patch` 暂存新建 `res://addons/g225_symbol.gd`，返回 `staged=true`；
- `review_symbols_new_disk_absent`：该文件应用前不在磁盘；
- `review_symbols_new_scan`：项目级查询与 `paths=["res://addons"]` 目录查询都能找到 `g225_staged_symbol`，命中的 symbol `staged=true`。

结果：

- G200 `G200_FAILURES=0`，`--g207-revert` 也 PASS；
- G126 repair / budget PASS；
- G72 PASS；
- G166 headless 105 项 PASS；
- `tools/check.py`：`123 tools, 12 capabilities, 173 Python files`，`checks: OK`。

## 4. 边界

1. `script.run`、场景运行、测试、`runtime.*` 执行磁盘上已经应用的文件；未应用的暂存代码不应被执行，这是 staged 模型的安全边界，不是符号读取遗漏。
2. `workspace.batch` 的 `mkdir`、二进制/压缩资源、`scene.save` 仍直接写盘；G227/G229 已把 batch 的文本写入与文本 `copy/move/delete` 接入 overlay，G230 已把 `project.create` 与文本 `resource.save` 接入。
3. `workspace.read mode=tree` 在 G225 时仍来自磁盘；G226 已改为 overlay 优先，见 `234-g226-staged-tree.md`。
4. `workspace.symbols` 只覆盖 GDScript；其他语言没有符号索引。
5. 暂存新建文件如果位于一个磁盘上不存在的新目录，显式目录查询仍会因 `path not found` 失败；项目级查询不受影响。

## 5. 变更文件

- `engine/modules/agent/workspace/code_service.cpp`
- `specs/tools/workspace.toml`
- `engine/modules/agent/register_tools.cpp`（生成）
- `tests/fixtures/g126-project/addons/g126_probe/plugin.gd`
- `tests/g126_plan_repair.py`
- 本文件、`docs/232-g224-staged-diagnostics.md`、`docs/INDEX.md`
