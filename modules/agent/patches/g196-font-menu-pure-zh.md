# g196：字体族菜单去掉重复英文

## 为什么必须改上游

菜单文字在 `editor/scene/gui/font_config_plugin.cpp` 的 `EditorPropertyFontNamesArray` 构造函数里，agenthost 无法替换。G195 已经给菜单项保存了英文 `item_metadata`，本轮只把显示文字改成纯中文。

## 改了什么

- 前五项显示文字：`无衬线字体`、`衬线字体`、`等宽字体`、`装饰字体`、`手写字体`。
- 删除这五项重复的英文 tooltip。
- 保留 `item_metadata` 的英文值，选择时仍写 `Sans-Serif` 等。
- 系统字体项和 `_add_font()` 的 metadata 读取逻辑不变。

## 应用

在 G195 之后应用：

```text
git apply engine/patches/g196-font-menu-pure-zh.patch
```

只改 `editor/scene/gui/font_config_plugin.cpp`。

## 撤回

上游正式中文化该菜单后删除本补丁即可；`font_names` 数据没有变化，已有资源不受影响。
