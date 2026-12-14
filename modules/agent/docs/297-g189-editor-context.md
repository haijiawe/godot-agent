# G189 编辑器上下文工具

本轮把 Agent 需要、但此前没有包成工具的编辑器上下文接到工具面：

| 工具 | 能力 | 动作 |
|---|---|---|
| `editor.scene_tabs` | `editor.control` / T2 | `list`、`activate`、`save`（current/all）、`close` |
| `editor.script_state` | `editor.read` / T1 | 当前脚本路径、光标行列、选区、已打开脚本 |
| `resource.import_queue` | `resource.write` / T2 | `state`、`scan`（full/changes）、`reimport` |
| `editor.run_state` | `editor.control` / T2 | `state`、`play`（current/main/custom）、`stop` |

## 设计边界

- 写动作统一走动态确认门：`save`、`close`、`scan`、`reimport`、`play`、`stop` 未确认返回 `confirmation_required` 和一次性 `confirm_token`；只读动作直接返回。
- `close` 在当前工程存在未保存场景时拒绝，要求先 `save`，避免 Agent 触发模态保存对话框。
- `resource.import_queue` 只暴露公开的扫描/导入状态、进度和无效导入样本；Godot 没有公开逐项导入队列顺序，因此不承诺内部队列条目列表。
- `editor.script_state` 通过 `ScriptEditor::get_current_editor()` 的公开基编辑器读取，不碰 `EditorNode` 私有字段。

## 契约与验证

- 规格：`specs/tools/editor.toml`、`resource.toml`、`engine.toml`；`register_tools.cpp` 重新由 `tools/gen-tool-specs.py` 生成。
- 回归：`tests/g189_editor_context.py`，真实 headless 编辑器 **33/0 PASS**。
- 构建：`4.8.stable.custom_build.6a4c1b342`；`python tools/check.py` 为 OK。
- 工具面：`tools/list` **150** 个工具，四个新工具均可见。

## 仍不建议硬开的内部接口

`EditorInspector` 多选/自定义属性编辑器、`EditorRunBar` 运行参数与嵌入窗口、`EditorNode` 布局/场景关闭确认、导入队列逐项顺序，仍属于内部实现细节；当前收益低于维护风险。
