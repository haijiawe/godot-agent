# G200 审阅页真实差异

## 1. 结论

G199 的审阅页此前只有文件列表和一个手动粘贴补丁的输入框；页面有“审阅”之名，没有“看到改了什么”之实。G200 补上了两件事：

1. 审阅页改成左右分栏：左侧本会话写入/修改的文件，右侧逐行差异。
2. 写入前捕获文件基线，写入后计算真实 `+N −M`，不再用当前文件内容冒充 diff。

没有基线、二进制文件、超大文件会明确显示原因；页面不编造差异，也不承诺尚未实现的“全部撤销”。

## 2. 界面

| 区域 | 实现 |
|---|---|
| 左栏 `ReviewFilePane` | `本会话改动` + `ReviewFiles`；每项显示相对路径与 `+N −M`，双击在文件系统定位 |
| 左栏底部 `ReviewSelected` | 当前文件相对路径与增删计数；空会话显示 `暂无改动文件` |
| 右栏 `ReviewDiffPane` | `差异` 标题 + 真实 diff 日志；底部保留手动补丁输入、预览、接受、拒绝 |
| 右栏 `DiffLog` | 行号 + 上下文（灰）/ 新增（绿）/ 删除（红）；顶部显示路径与 `+N −M` |
| 空态/降级 | 没有基线、二进制、文件过大分别给出中文说明，不显示假红绿行 |

布局节点：

```text
Diff (TabContainer 内容页)
└─ ReviewSplit (HSplitContainer)
   ├─ ReviewFilePane (VBoxContainer)
   │  ├─ 本会话改动
   │  ├─ ReviewFiles (ItemList)
   │  └─ ReviewSelected (Label)
   └─ ReviewDiffPane (VBoxContainer)
      ├─ 差异
      ├─ ReviewDiffHint
      ├─ DiffInput
      ├─ DiffPreview / DiffAccept / DiffReject / DiffStatus
      └─ DiffLog
```

## 3. 基线从哪里来

基线在 **工具真正执行前** 捕获，位置是 `LlmAgent::_call_tool()` 调用 `AgentHost::call_tool_ex()` 之前：

```text
LLM 发出 write 工具调用
  → _capture_write_baselines()
      → 解析参数里的 path
      → workspace.apply_patch 额外解析 patch 的 +++ b/ 目标
      → 文本扩展名读取当前内容，记录 exists/text/text_supported
  → AgentHost 执行写入
  → resources() 重新读取当前文件并计算行级差异
```

支持范围：

- 文本扩展名：`gd / cs / tscn / tres / json / md / txt / gdshader / py / rs / toml / yml / yaml / csv / xml / html / css / js / ts / sql / ini` 等。
- 文件不存在时记录 `exists=false`，可显示“新建文件”（全部为新增）。
- 文件被删除时记录 `before_exists=true / after_exists=false`，可显示“删除文件”（全部为删除）。
- 行级差异上限：单边 2000 行、`n*m <= 4,000,000`；超出显示“文件过大，未生成逐行差异”。
- 二进制文件显示“二进制文件，不显示文本差异”。
- 同路径先写后读不会把 `action=write` 降级为 `read`，否则审阅列表会丢掉真实写入。

这不是 Git diff：没有 `HEAD` 基线，也不解析 Git 历史；它比较的是“本会话这次写入前”和“写入后”的磁盘内容。重启后旧会话没有内存基线，会显示“没有写入前基线”，而不是猜。

## 4. 数据字段

`AgentHost.llm_resources()` 的写入条目新增：

| 字段 | 含义 |
|---|---|
| `diff_available` | 是否有可用的写入前基线 |
| `diff_supported` | 是否成功生成文本行级差异 |
| `diff_reason` | `binary` 或 `too_large` |
| `before_exists` / `after_exists` | 写入前后文件是否存在 |
| `added` / `removed` | 新增/删除行数 |
| `diff` | 操作数组：`{op: ctx|add|del, text, old, new}` |

`diff` 只包含行级操作，不包含 hunk 头；UI 自己负责行号与配色。

## 5. 验证

构建：

```powershell
cd D:\godot-master\godot-master
uvx --from scons --with zstandard scons platform=windows target=editor `
  accesskit=no d3d12=no module_agenthost_enabled=no module_agent_enabled=yes -j6
```

结果：`scons: done building targets`，退出码 0。

G200 真 diff 回归（确定性 SSE，真实引擎、真实 `workspace.apply_patch`）：

```powershell
python tests\g200_review_diff.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe `
  --timeout 240
```

结果：`G200_RESULT=PASS`。探针断言：

- `resource_write_entry`：写入条目存在且 `action=write`；
- `diff_available` / `diff_supported`：有基线且生成文本 diff；
- `diff_added=1` / `diff_removed=0`：与一行补丁一致；
- `diff_line`：`diff` 数组里有新增行文本；
- `ui_diff_text`：`DiffLog` 真实渲染新增行；
- `ui_selected_counts`：`ReviewSelected` 显示 `+1`。

G200 真窗口截图（同一场景，headful）：

```powershell
python tests\g200_review_diff.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe `
  --headful --timeout 240 `
  --shot E:\GitHub\我的项目\godot-agent-v2-wt\docs\evidence\g199\review-diff.png
```

结果：`G200_RESULT=PASS`，截图落到 `docs/evidence/g199/review-diff.png`。

相关回归：

- `G166_CHECKS=80`，退出码 0；审阅页左右分栏、`ReviewSelected`、空态通过。
- `G133_RESULT=PASS`：资源面板仍能列出读取/写入资源，未因 diff 注解改变数量或路径。
- `G126_RESULT=PASS`：`workspace_apply_patch` 的修复流程未回归。

## 6. 尚未完成

1. **没有 hunk 级接受/驳回**。当前是文件级 diff 展示；底部“接受/拒绝”仍走手动补丁预览链路，不是对自动 diff 的逐 hunk 操作。
2. **没有批量丢弃**。改动汇总条只导航到审阅页，不伪造“全部撤销”；真正的撤销仍依赖工具事务/补丁。
3. **基线不持久化**。基线只存在当前 `LlmAgent` 内存中；切到旧会话或重启编辑器后，旧写入没有基线，会明确显示不可用。
4. **不做 Git 历史 diff**。没有 `HEAD`/暂存区比较，只有本会话写入前/后。
5. **大文件降级**。超过行数/矩阵上限只显示提示，不生成差异。

## 7. 代码位置

- `engine/modules/agent/llm/llm_agent.cpp`
  - `_capture_write_baselines()`：写入前捕获；
  - `_scan_patch_target_paths()`：从 `workspace.apply_patch` 的 patch 提取目标；
  - `_build_line_diff()`：行级 LCS；
  - `resources()`：写入条目的 `diff_* / added / removed / diff` 注解；
  - `_record_resource()`：写后读不降级。
- `engine/modules/agent/llm/llm_agent.h`：`resource_baselines` 与捕获声明。
- `engine/modules/agent/ui/agent_dock.cpp`
  - `ReviewSplit` / `ReviewFilePane` / `ReviewDiffPane`；
  - `_select_review_file()`、`_render_review_diff()`、`_open_review_file()`；
  - `_render_resources()`：文件项相对路径、计数、metadata。
- `engine/modules/agent/ui/agent_dock.h`：`review_selected`、`_render_review_diff()`。
- `tests/g200_review_diff.py`：G200 测试驱动。
- `tests/g126_plan_repair.py`：确定性 SSE 的 `review_diff` 模式与 `--headful/--shot` 扩展。
- `tests/fixtures/g126-project/addons/g126_probe/plugin.gd`：G200 探针与截图钩子。
- `tests/fixtures/g166-workbench-layout/addons/g166_probe/plugin.gd`：审阅分栏与选中路径断言。
