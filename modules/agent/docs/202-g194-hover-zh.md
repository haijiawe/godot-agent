# G194：只能英文的标识补中文悬停

## 问题

G193 之后，场景树里 `Node` 已经显示“节点”，但其它内建类名、主题预览控件和字体族菜单仍然只有英文。用户要求：**英文标识保留，不要硬改；鼠标靠近时出现中文翻译**。

## 改动

### 1. 场景树节点类型

`SceneTreeEditor::_update_node_tooltip` 的显示逻辑改为：

- 先走 `TTR(type_name)`；有词条时直接显示中文（例如 `Node2D` → `2D 节点`）。
- 没有词条时查新增的 `_get_scene_tree_node_type_zh()` 回退表，显示 `英文（中文）`。
- 自定义脚本类型不翻译；节点名保持用户命名。

回退表覆盖 64 个常用节点类，包括 `Sprite2D`、`Camera2D`、`AnimationTree`、`CharacterBody2D/3D`、`RigidBody2D/3D`、`CollisionShape2D/3D`、`MeshInstance3D`、`AudioStreamPlayer*`、`TileMapLayer` 等。

```text
Sprite2D（2D 精灵）
Camera2D（2D 相机）
AnimationTree（动画树）
CharacterBody3D（3D 角色身体）
```

### 2. 主题预览控件

`theme_editor_preview.cpp` 增加 `_set_theme_preview_tooltip()`，给预览里的 `Label`、`Button`、`Flat Button`、`CheckButton`、`CheckBox`、`MenuButton`、`OptionButton`、`LineEdit`、`TextEdit` 加 `英文（中文）` tooltip。英文控件文字本身不变。

### 3. 字体族菜单

`font_config_plugin.cpp` 给 `Sans-Serif`、`Serif`、`Monospace`、`Fantasy`、`Cursive` 五个菜单项加中文 tooltip（无衬线字体、衬线字体、等宽字体、装饰字体、手写字体）。

后续 G195/G196 把前五项改成菜单直接显示纯中文，并移除了重复英文 tooltip；见 `docs/204-g196-font-menu-pure-zh.md`。

## 验证

构建 `EXIT=0`，耗时 1:27；扩展映射后增量构建 0:31。

无头编辑器探针打开含 `Sprite2D`、`Camera2D`、`AnimationTree`、`CharacterBody3D`、`AudioStreamPlayer` 的临时场景，读取真实 `TreeItem` tooltip，并同时打印节点真实类名：

```text
G194_ITEM|Sprite|Sprite\n类型： Sprite2D（2D 精灵）
G194_REAL|Sprite|Sprite2D
G194_ITEM|Camera|Camera\n类型： Camera2D（2D 相机）
G194_REAL|Camera|Camera2D
G194_ITEM|Anim|Anim\n类型： AnimationTree（动画树）
G194_REAL|Anim|AnimationTree
G194_ITEM|Body|Body\n类型： 3D 角色身体
G194_REAL|Body|CharacterBody3D
G194_ITEM|Sound|Sound\n类型： 音频流播放器
G194_REAL|Sound|AudioStreamPlayer
```

探针 `PROBE_EXIT=0`，日志 0 条 `SCRIPT ERROR` / `ERROR`。证据：`docs/evidence/g194/tooltip.txt`。

### 真窗口 UI 补充验收

主题预览：真实编辑器打开 `Theme` 资源，悬停 `Flat Button`，实际生成 `TooltipPanel`（`PopupPanel` 尺寸 `199×27`，位置 `(798, 918)`），控件工具提示为 `Flat Button（扁平按钮）`。

- `docs/evidence/g194/theme-preview.png`：主题预览原始截图（无 tooltip 层）。
- `docs/evidence/g194/theme-tooltip-panel.png`：真实 `TooltipPanel` 纹理（`199×27`）。
- `docs/evidence/g194/theme-tooltip.png`：把真实 tooltip 纹理按真实 `PopupPanel.position` 叠回预览截图后的验收图。

字体族菜单：真实编辑器打开 `SystemFont` 的 `font_names`，展开数组并打开 `Add Element` 菜单，真实 `PopupMenu` 项数 `97`，第一项工具提示由运行时回读为 `无衬线字体（Sans-Serif）`。

- `docs/evidence/g194/font-menu.png`：菜单完整纹理（`305×1020`，含系统字体）。
- `docs/evidence/g194/font-menu-top.png`：前五个字体族菜单项。
- `docs/evidence/g194/font-menu.txt`：真实菜单探针回读行：

```text
G194_MENU|@PopupMenu@21793|true|97|(12, 0)|(305, 1020)|无衬线字体（Sans-Serif）
```

两处都没有改动英文原文，也没有改菜单文字、控件文本或字体值；探针过程无脚本错误，菜单可正常打开。

## 影响审查

- **不改类型标识**：`get_class()`、节点路径、脚本 `$NodePath`、`ClassDB` 匹配、场景序列化都没有变；探针同时回读真实类名，确认仍是 `Sprite2D` / `CharacterBody3D` 等。
- **只影响显示**：场景树只改 tooltip 字符串；主题预览和字体菜单只增加 `tooltip_text`，不改变控件文本、布局、点击行为或字体值。
- **没有词条不会坏**：`TTR` 未命中时保留英文；回退表也没有命中时仍显示原类名。
- **插件无改动**：本次没有动 AgentDock 的插件逻辑、权限和工具分发；启动探针里 `AGENT_DOCK_READY` 正常，未复现之前的插件崩溃。
- **性能可忽略**：tooltip 只在节点项创建/描述变化时拼接，新增一次线性查表（64 项）。

## 限制

- 主题预览已拿到真实 `TooltipPanel` 纹理并回贴到同一编辑器截图；`theme-tooltip.png` 是**真实编辑器截图 + 真实 tooltip 纹理的合成验收图**，不是一次性屏幕抓图（Godot 的 tooltip 是独立 `PopupPanel` 窗口，编辑器主视口截图不含它）。
- 字体族菜单已真实打开并回读菜单项 tooltip；菜单项悬停时的独立 tooltip 窗口没有单独截成一张图，验收依据是 `font-menu.txt` 的运行时回读值。
- 这里做的是“悬停中文”，不是把所有英文永久替换成中文；`Sprite2D` 这类标识仍显示英文，中文只在靠近时出现。

后续：G195 把前五个通用字体族改成菜单直接显示中文，系统字体名仍保持英文原名，见 `docs/203-g195-font-family-menu-zh.md`。
