# g188：检查器枚举/标志标签中文

## 为什么必须改上游

`EditorPropertyEnum`、`EditorPropertyFlags`、`EditorPropertyTextEnum` 的可见文本直接来自
`ClassDB` 属性 hint（例如 `Label` 的 `Left`、`Top`、`Off`、`Trim Spaces After Break`）。
这些控件会关闭节点自动翻译，因为控件同时承载序列化值；只在 Agent 模块里改不到这些控件。
因此把“翻译可见标签、保留原始值”落到 `editor/inspector/editor_properties.cpp`，并补
`editor/translations/editor/zh_Hans.po`。

## 改动

`editor/inspector/editor_properties.cpp`：

- 新增 `_translate_editor_option_text()`，通过 `TranslationServer::get_editor_domain()` 查编辑器词条。
- `EditorPropertyEnum::setup()`：翻译 option 文本，多标签用中文顿号连接；`item_metadata` 仍是原值。
- `EditorPropertyFlags::setup()`：翻译每个 CheckBox 文本；标志位值不变。
- `EditorPropertyTextEnum::{setup,update_property}()`：翻译 option 显示名；`item_metadata` 仍是原值。

`editor/translations/editor/zh_Hans.po` 追加常见枚举/标志：

- `Off` 关闭、`Bottom` 底部、`Arbitrary` 按字符、`Word` 按单词、`Word Smart` 智能按单词。
- `Trim Spaces` 修剪空格、`Trim Spaces After Break` 断行后修剪空格、`Trim Spaces Before Break` 断行前修剪空格。
- `Kashida Justification` 卡西达对齐、`Word Justification` 按词两端对齐、`Justify Only After Last Tab` 仅在末个制表符后两端对齐。
- `Do Not Skip` 不跳过、`Do Not Skip Single Line` 单行不跳过、`Skip Last Line` 跳过末行、`Skip Last Line With Visible Characters` 有可见字符时跳过末行。
- `Characters Before/After Shaping`、`Inherited`、`Auto`、`LTR`、`RTL`。
- 常见节点枚举：`Static` 静态、`Kinematic` 运动学、`Rigid` 刚体、`Character` 角色、`Subtract` 减去、`Multiply` 相乘、`Clamp` 钳制、`Layer` 层、`Mask` 遮罩。
- 可见性与变换：`Visible` 可见、`Hidden` 隐藏、`When Visible` 可见时、`When Hidden` 隐藏时、`Parent` 父级、`World` 世界、`Forward` 正向、`Backward` 反向。

## 应用

```powershell
cd D:\godot-master\godot-master
git apply --check 'E:\GitHub\我的项目\godot-agent-v2-wt\engine\patches\g188-editor-zh-options.patch'
git apply       'E:\GitHub\我的项目\godot-agent-v2-wt\engine\patches\g188-editor-zh-options.patch'
```

补丁只改编辑器检查器的显示文本与中文词条，不改属性值、序列化格式或运行时行为。
应用后按正常编辑器构建命令重编；`editor/editor_builders.py::make_translations` 会从 PO
重新生成 `editor_translations.gen.*`。

## 撤除

上游若支持检查器枚举走翻译域（或 `EditorPropertyEnum` 不再禁用自动翻译），删除本补丁的
代码 hunk，保留中文词条即可。
