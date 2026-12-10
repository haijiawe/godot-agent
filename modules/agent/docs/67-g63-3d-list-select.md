# G63 3D `list_select` 工具模式

> 状态：已完成。真机 `tests/g63_editor_list_select_3d.py` 16 项 0 失败（headless `%TEMP%\g63-test-headless-3.out`，真窗口 `%TEMP%\g63-test-headful-1.out`，构建 `%TEMP%\g63-build-3.log`）。

## 1. 缺口

`editor.view tool_mode` 在 3D 下原来只支持 `select/move/rotate/scale/transform/ruler`。
G61 已经把 2D 的 `edit_pivot/list_select` 补上，但 3D 的 “Show List of Selectable Nodes”
仍然不可达：`Node3DEditor::tool_mode` 有公开 getter，没有公开 setter，相关按钮
`tool_button[TOOL_MODE_LIST_SELECT]` 也是私有成员。

G63 不新增工具，把 `list_select` 加进现有 `editor.view tool_mode`，G63 时仍是 59 个产品工具（G64 后为 62 个）。

## 2. 实现

- `_set_tool_mode_3d("list_select")` 单独走按钮触发路径：
  1. 按 `EditorIconManager` 的 `ListSelect` 图标在 `Node3DEditor` 子树里找按钮；
  2. 找不到再按 accessibility name `Show List of Selectable Nodes`；
  3. 再找不到按 tooltip 里的 `list of selectable nodes`；
  4. `emit_signal("pressed")`，由 Godot 原生 `_menu_item_pressed(MENU_TOOL_LIST_SELECT)`
     统一设置 `tool_mode`、按钮 pressed 状态和 gizmo 高亮。
- 读取仍走已有的 `Node3DEditor::get_tool_mode()` 和 `_tool_mode_3d()`；
  `TOOL_MODE_LIST_SELECT` 原本就映射为 `"list_select"`，不需要改读取侧。
- 3D 的 `supported` 列表补上 `list_select`；dry-run 只回报请求值，不按按钮。

**为什么图标是第一判据**：首次实现只按 accessibility name / tooltip 找按钮，真机返回
`unsupported`。这两个字段都是可翻译文本，会随编辑器语言变化；图标来自
`EditorIconManager` 的缓存对象，与语言无关，且同一对象可以直接做 `Ref` 比较。
文本判据保留为回退，不删除。

## 3. 验收

`tests/g63_editor_list_select_3d.py` 复用 `tests/fixtures/g61-project` 的 3D 场景，覆盖：

1. 工具面仍是 59 个，3D 场景能打开，主屏幕是 3D，初始模式是 `transform`。
2. `tool_mode name=list_select` 返回 `applied=true/current=list_select/space=3d`。
3. `state` 回读 `tool_mode_3d=list_select`。
4. 连续第二次切 `list_select` 仍然成功（幂等）。
5. 切回 `move` 仍正常，证明没有把按钮查找写死成单向状态。
6. dry-run 请求 `transform` 时返回 `current=transform/applied=false`，真实状态仍是
   `list_select`。
7. 非法模式返回 `unsupported`，`supported` 里包含 `list_select`。
8. 最后切回 `select`，确认可恢复。

结果：headless 16/0、真窗口 16/0。

回归：G38 28/0（编辑器视口读写）、G60 36/0（追加选择）、G61 43/0（锁/组与 2D 模式）、
G62 23/0（全工程重导入）。

## 4. 边界

- 只切换工具模式，不执行 “list select” 的后续弹窗选择；真正点击节点后 Godot 会弹出
  候选列表，该弹窗仍由 `editor.ui` 域处理。
- 依赖工具栏按钮存在；若上游把按钮移出 `Node3DEditor` 子树或换掉 `ListSelect` 图标，
  会回退到 accessibility name / tooltip，再失败就返回 `unsupported`，不会伪造成功。
- 不修改 `Node3DEditor` 私有成员，不引入引擎 patch。
