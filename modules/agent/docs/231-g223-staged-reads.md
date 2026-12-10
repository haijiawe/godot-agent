# G223：staged 读取面与诚实的审批文案

> 状态：已实现并验收；`workspace.read mode=file/bytes` 与 `workspace.search` 现在都优先读当前会话的 staged overlay；审批卡按工具区分“批准后暂存 / 批准后执行”。

## 1. 问题

G222 把 `workspace.apply_patch` 改成了会话级 overlay，但只有 `workspace.read mode=file` 和审阅 diff 读 overlay。agent 在应用前如果用 `workspace.read mode=bytes` 或 `workspace.search` 复核，会看到磁盘旧内容，等于“自己刚写的补丁查不到”。

同时，G222 把审批卡底部的说明统一改成了“批准后先进入暂存；应用时才写入项目文件”。这句话只对 `workspace.apply_patch` 成立；`workspace.batch`、`project.create`、scene/resource 保存等并非全部走暂存。审批卡还会无条件写“撤销点已创建”，而 staged patch 的撤销点要等应用时才建立。G227 之后 `workspace.batch` 的 UTF-8 文本 `write` 已进入暂存，G229 之后文本 `copy/move/delete` 也进入暂存；审批文案改为“文本改动暂存 / 文本写入、复制、移动、删除先进入暂存；二进制与建目录直接执行”。

G223 收的是这两个口径：

1. staged 内容要能被 agent 的读取面看到；
2. UI 不能说与工具实际行为不符的话。

## 2. 实现

### 2.1 `workspace.read mode=bytes` 读 overlay

在 `workspace_read.cpp` 的 bytes 分支之前查 `AgentHost::get_staged_text()`：

- 文件已被暂存删除：返回 `not_found`，消息明确 `staged for deletion and has not been applied`，`data.staged=true`；
- 文件有暂存内容：把 overlay 文本按 BOM 编码成 UTF-8 字节，再做 offset / max_bytes 切片，返回与磁盘 bytes 相同的 `base64`、`bytes`、`returned_bytes`、`sha256`、`sha256_scope` 形状，并加 `staged=true`；
- 没有 overlay：走原磁盘读取。

`text_to_utf8_bytes()` 从 `read_staged_text()` 里抽出来，file 和 bytes 两条路径共用同一套 BOM 编码。

### 2.2 `workspace.search` 读 overlay

- 在 `collect_files()` 之后追加当前 session 的 staged 新建文件：只接受 `res://`、通过 include/exclude、非二进制扩展名、不在 `.git/.godot` 下、`after_exists=true` 的条目；
- 循环每个候选文件时先查 overlay：
  - 暂存删除：跳过；
  - 暂存修改/新建：用 overlay 文本做匹配，`scanned_files` 正常计数；
  - 无 overlay：仍读磁盘；
- 命中项增加 `"staged": true`，调用方可以区分这是尚未应用的搜索结果。

### 2.3 审批卡文案

`AgentDock::_render_chat()` 在 `has_approval` 时读取 `approval.tool`：

- `workspace.apply_patch`：
  - meta：`... · 批准后暂存`
  - detail：`批准后先进入暂存；应用时才写入项目文件。`
- 其他工具：
  - meta：`... · 批准后执行`
  - detail：`批准后执行；该工具会直接写入项目文件。`

默认 `ChatApprovalDetail` 也改成通用文案，避免审批卡还没刷新时短暂显示 staged 语义。

## 3. 验证

构建：

```text
scons platform=windows target=editor accesskit=no d3d12=no \
  module_agenthost_enabled=no module_agent_enabled=yes -j6
EXIT=0
```

G200 `review_diff` 新增断言：

- `review_read_sees_staged`：`workspace.read mode=file` 已存在；
- `review_bytes_sees_staged`：`workspace.read mode=bytes` 的 base64 解码后含 `G200 review diff line`；
- `review_search_sees_staged`：`workspace.search` 命中 `main.gd` 且该条 `staged=true`；
- 原有 `review_staged_disk_*`、`review_apply_*` 仍 PASS，说明读取面看到 overlay 的同时磁盘仍未写入。

回归：

- G200 `--g207-revert`：staged create / skip 语义 PASS；
- G166 headless：105 项 PASS；
- G72：PASS；审批截图 `docs/evidence/g223/approval-staged.png` 显示 `批准后暂存` 与 `批准后先进入暂存；应用时才写入项目文件。`
- `tools/check.py`：OK。

## 4. 边界

1. `workspace.read mode=tree` 仍不合并 overlay，目录列表和 size 仍来自磁盘。
2. `workspace.symbols`、`script.run`、场景运行、测试仍读磁盘；`workspace.diagnostics` 已由 G224 接入 overlay。
3. `workspace.batch` 的 `mkdir`、二进制/压缩资源、`scene.save` 仍直接写盘；G227 已把 batch 的 UTF-8 文本 `write` 接入 overlay，G229 已把文本 `copy/move/delete` 接入，G230 已把 `project.create` 与文本 `resource.save` 接入，审批卡按工具区分文案。
4. 搜索的 `scanned_files` 会把 staged 新建文件计入，但 `scanned_dirs` 仍只来自磁盘扫描。

## 5. 变更文件

- `engine/modules/agent/workspace/workspace_read.cpp`
- `engine/modules/agent/workspace/search_tool.cpp`
- `engine/modules/agent/ui/agent_dock.cpp`
- `tests/fixtures/g126-project/addons/g126_probe/plugin.gd`
- `tests/g126_plan_repair.py`
- `docs/evidence/g223/approval-staged.png`
- 本文件、`docs/206`、`docs/230`、`docs/INDEX.md`
