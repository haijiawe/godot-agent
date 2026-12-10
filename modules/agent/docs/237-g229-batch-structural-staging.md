# G229：`workspace.batch` 的文本 copy / move / delete 进入 staged overlay

> 状态：已实现并验收。主对话对文本文件执行 `workspace.batch action=copy/move/delete` 时，先进入会话暂存；应用前磁盘不变。`mkdir` 与二进制 copy/move/delete 仍直接执行。

## 1. 问题

G227 只把 `workspace.batch` 的 UTF-8 `write` 接入了 overlay，`copy/move/delete` 仍直接操作磁盘。G228 让审阅页不再把它们误称为“暂存”，但用户仍无法在应用前审阅这些结构操作：

- LLM 复制一份脚本、移动一个文本资源、删除一个文本文件，都会立刻改变项目；
- 审阅页只能显示“已写入”，无法像 patch 一样先看 diff 再应用；
- 同批里 `write` 暂存、`copy/move/delete` 直接执行，语义割裂；
- 直接 `move`/`delete` 的失败没有整批重验与撤销点。

## 2. 实现

`engine/modules/agent/workspace/workspace_batch.cpp`：

- 当 `p_ctx.stage_writes && !dry_run` 且目标会话存在时，`copy/move/delete` 先尝试 `read_text_file()` 读取源文件（上限 16 MiB）。
- `copy`：把源文本、BOM 作为 after 内容暂存到目标路径；目标必须不存在（沿用原来的 destination 检查）。
- `move`：先暂存目标副本，再把源路径暂存为删除（`after_exists=false`）；任一步失败都会丢弃已暂存的目标，避免半套 overlay。
- `delete`：把源路径暂存为删除，磁盘文件保留到应用时。
- `mkdir`、二进制文件、读取失败的源文件仍走原来的直接执行路径。
- 暂存成功后返回项带 `staged=true`、`written=false`；`completed` 递增，批次继续执行后续操作。
- 原有的 `staged_conflict` 保护保留：源或目标已经在本会话或本批次暂存时，结构操作直接报错，要求先应用/丢弃或拆批。

`engine/modules/agent/ui/agent_dock.cpp`：

- `workspace.batch` 审批卡改为 `· 文本改动暂存`；
- detail 改为“文本写入、复制、移动、删除先进入暂存；二进制与建目录直接执行。”

`specs/tools/workspace.toml` 同步更新 summary，并重新生成 `engine/modules/agent/register_tools.cpp`。

## 3. 验证

构建：

```text
scons platform=windows target=editor accesskit=no d3d12=no \
  module_agenthost_enabled=no module_agent_enabled=yes -j6
EXIT=0
```

G126 `batch` 通过真实 `LlmAgent` 回路连续执行 5 个 batch 调用：

1. `write` 新建 `res://g227_llm_batch.txt`（暂存）；
2. `copy` `main.gd` → `res://g229_copy.txt`（暂存，应用前磁盘不存在）；
3. `move` `res://g229_move_src.txt` → `res://g229_move_dst.txt`（源仍在、目标不存在都成立）；
4. `delete` `res://g229_delete.txt`（应用前磁盘仍存在）；
5. `copy` `g130_shot.png` → `res://g228_direct.png`（二进制直接写盘，`staged=false`）。

应用后断言：

- `g227_llm_batch.txt`、`g229_copy.txt`、`g229_move_dst.txt` 存在；
- `g229_move_src.txt`、`g229_delete.txt` 已删除；
- `g228_direct.png` 在应用前就已存在，且审阅条目 `staged=false`。

回归结果：

- G126 batch：PASS；
- G126 repair：PASS；
- G200：`G200_FAILURES=0`、`G200_RESULT=PASS`；
- G72：PASS；
- G159 团队受控写入：91 项 PASS；
- G166 五屏布局：105 项 PASS；
- `tools/check.py`：`123 tools, 12 capabilities, 173 Python files`，`checks: OK`。

## 4. 边界

1. 只暂存可读为 UTF-8 的文本文件；二进制文件、超过 16 MiB 的文本仍直接执行。
2. `mkdir` 没有文件内容，仍直接执行；它不会进入审阅 diff。
3. `copy/move` 仍拒绝已存在的目标，`overwrite` 对结构操作不生效；这是原有契约，本次没有放宽。
4. 暂存 `copy/move` 的目标父目录不存在时，应用阶段会递归创建父目录；直接执行原本会失败，这是 staged 路径新增的行为，已在本文档登记。
5. `move` 在 overlay 中表现为“目标新增 + 源删除”两个暂存项；审阅页会显示两条记录，应用是一个整批事务。
6. 团队/子代理的 `stage_writes=false`，仍由团队审批门控制，批准后直接落盘。
7. `scene.save` 仍直接写盘；G230 已把 `project.create` 与文本 `resource.save` 接入 overlay，二进制/压缩资源仍直接写盘。

## 5. 变更文件

- `engine/modules/agent/workspace/workspace_batch.cpp`
- `engine/modules/agent/ui/agent_dock.cpp`
- `specs/tools/workspace.toml`
- `engine/modules/agent/register_tools.cpp`（生成）
- `tests/fixtures/g126-project/addons/g126_probe/plugin.gd`
- `tests/g126_plan_repair.py`
- 本文件、`docs/02`、`docs/206`、`docs/228`–`236`、`docs/INDEX.md`
