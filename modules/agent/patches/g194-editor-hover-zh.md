# g194：只能英文的标识补中文悬停

## 做什么

- 场景树节点类型：`TTR` 命中时显示中文；未命中时查 64 个常用类名回退表，显示 `英文（中文）`。
- 主题预览：`Label`、`Button`、`Flat Button`、`CheckButton`、`CheckBox`、`MenuButton`、`OptionButton`、`LineEdit`、`TextEdit` 增加中文 tooltip。
- 字体族菜单：`Sans-Serif`、`Serif`、`Monospace`、`Fantasy`、`Cursive` 增加中文 tooltip。
- 英文标识、控件文本、`get_class()`、节点路径、序列化全部不动，只加显示层 tooltip。

## 验证

构建 `EXIT=0`。无头编辑器探针读取真实场景树 tooltip：

```text
G194_ITEM|Sprite|Sprite\n类型： Sprite2D（2D 精灵）
G194_REAL|Sprite|Sprite2D
G194_ITEM|Body|Body\n类型： 3D 角色身体
G194_REAL|Body|CharacterBody3D
```

## 应用

在 G193 之后应用。改 `editor/scene/scene_tree_editor.cpp`、`editor/scene/gui/theme_editor_preview.cpp`、`editor/scene/gui/font_config_plugin.cpp`。
