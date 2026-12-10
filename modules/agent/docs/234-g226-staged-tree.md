# G226：staged tree

> 状态：已实现并验收；`workspace.read mode=tree` 现在列出当前会话的 staged overlay，而不是只反映磁盘。

## 1. 问题

G225 之后，文本读取、搜索、诊断、符号查询都能看到暂存内容，但 `workspace.read mode=tree` 仍只遍历 `DirAccess`：

- 暂存新建的文件不会出现在目录树里；
- 暂存修改的文件仍显示磁盘旧大小；
- 暂存删除的文件仍被列出；
- agent 在应用前用目录树确认改动范围时，会得到与审阅页不一致的结果。

## 2. 实现

`engine/modules/agent/workspace/workspace_read.cpp`：

- `collect_tree()` 增加 `AgentHost *` 与 `session_id`，并维护 `staged_paths`。
- 每个磁盘条目先查 `get_staged_text()`：
  - 暂存删除：跳过该条目，不计数；
  - 暂存修改/新建：`size` 用 overlay 文本的 UTF-8 字节数（含 BOM），条目加 `staged=true`，并记入 `staged_paths`；
  - 无 overlay：保持原 `FileAccess::get_size()`。
- 磁盘目录遍历完后，补入当前目录下的暂存新建文件：
  - 只取 `after_exists=true`、属于当前逻辑目录的直接子项；
  - 跳过与磁盘条目重名的路径；
  - 遵守 `include_hidden` 与 `max_entries`；
  - 条目同样带 `staged=true`，并计入 `file_count`、`staged_paths`。
- `data.staged_paths` 只在非空时返回。

## 3. 验证

构建：

```text
scons platform=windows target=editor accesskit=no d3d12=no \
  module_agenthost_enabled=no module_agent_enabled=yes -j6
EXIT=0
```

G200 `review_diff` 新增：

- `review_tree_sees_staged`：暂存修改 `res://main.gd` 后，项目树中该条目 `staged=true`，`size` 大于磁盘文件；
- `review_tree_sees_new_staged`：暂存新建 `res://addons/g225_symbol.gd` 后，`res://addons` 目录树出现该条目，`staged=true`，同时 `staged_paths` 包含它，磁盘仍不存在。

G200 `G200_FAILURES=0`；G126 repair/budget、G72、G166 105 与 `tools/check.py` 保持通过。

## 4. 边界

1. 目录树不会凭空合成“只在暂存里存在的新目录”条目。暂存新建文件如果位于磁盘上不存在的新目录，项目根树的父目录不会出现；直接查询该父目录路径仍可列出其直接暂存子项。
2. `script.run`、场景运行、测试、`runtime.*` 执行磁盘上已经应用的文件；未应用的暂存代码不应被执行，这是 staged 模型的安全边界，不是目录树读取遗漏。
3. `workspace.batch` 的 `mkdir`、二进制/压缩资源、`scene.save` 仍直接写盘；G227/G229 已把 batch 的文本写入与文本 `copy/move/delete` 接入 overlay，G230 已把 `project.create` 与文本 `resource.save` 接入。
4. 目录树只反映文本 overlay；二进制文件、base64 写入与资源序列化不在 staged 模型内。

## 5. 变更文件

- `engine/modules/agent/workspace/workspace_read.cpp`
- `tests/fixtures/g126-project/addons/g126_probe/plugin.gd`
- `tests/g126_plan_repair.py`
- 本文件、`docs/232-g224-staged-diagnostics.md`、`docs/233-g225-staged-symbols.md`、`docs/INDEX.md`
