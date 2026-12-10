# g195：字体族菜单直接显示中文

## 为什么必须改上游

`EditorPropertyFontNamesArray` 的菜单只存在于 `editor/scene/gui/font_config_plugin.cpp`，agenthost 模块无法替换编辑器检查器的私有菜单。要直接改菜单项文字，只能在编辑器源码打补丁。

## 改了什么

- 构造 `PopupMenu` 时，前五个通用族显示 `中文（English）`。
- 每个菜单项写入英文 `item_metadata`；系统字体项也写入原名 metadata。
- `_add_font()` 用 `get_item_index()` + `get_item_metadata()` 取写入值，取不到才回退 `get_item_text()`。
- 菜单 ID、系统字体列表和 `font_names` 的存储格式不变。

## 应用

在 G194 之后应用：

```text
git apply engine/patches/g195-font-family-menu-zh.patch
```

只改 `editor/scene/gui/font_config_plugin.cpp`。

## 撤回

上游若正式中文化该菜单，删除本补丁即可；`font_names` 数据没有迁移，已保存的资源不受影响。若只撤显示层，保留 metadata 读取逻辑也不会改变行为。
