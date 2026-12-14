---
name: ui-layout-and-theme
title: UI 布局与主题
summary: 容器优先、锚点次之、绝对坐标最后；主题是资源，不是一堆散落的属性
when: 要做 HUD、菜单、按钮、血条、设置面板，或者要统一一套配色与圆角时
roles: [ui, art, tech-art]
tools: [ui.layout, scene.query, scene.mutate, theme.query, theme.mutate, theme.query, runtime.ui, playtest.run]
see: [scene-authoring, 2d-art-audio]
---

## 顺序：容器 → 锚点 → 坐标

UI 出问题九成是"用绝对坐标摆了一屏东西"。窗口一变、分辨率一换，全错位。正确的层级：

1. **容器**（`VBoxContainer`/`HBoxContainer`/`MarginContainer`/`GridContainer`）负责排列，子节点不需要写坐标
2. **锚点预设**（`anchor=full_rect`/`top_wide`/`center`…）负责贴边与居中，跟着父容器缩放
3. **绝对坐标**只给确实要固定位置的东西（一个 16×16 的生命图标），并且写清楚为什么

`ui.layout` 一次调用建整棵树，`parent` 写在子节点的 `parent` 字段里，父节点必须先出现：

```
ui.layout nodes=[
  {"name":"HUD","type":"CanvasLayer","anchor":"full_rect"},
  {"name":"TopBar","type":"MarginContainer","parent":"HUD","anchor":"top_wide","properties":{"offset_bottom":56}},
  {"name":"Row","type":"HBoxContainer","parent":"HUD/TopBar"},
  {"name":"Health","type":"ProgressBar","parent":"HUD/TopBar/Row","properties":{"value":100,"show_percentage":false}},
  {"name":"Score","type":"Label","parent":"HUD/TopBar/Row","text":"0"},
  {"name":"Menu","type":"VBoxContainer","parent":"HUD","anchor":"center","offset":[]}
]
```

`anchor` 取这些预设之一：`full_rect`、`top_wide`、`bottom_wide`、`left_wide`、`right_wide`、`hcenter_wide`、`vcenter_wide`、`center`、四个角。写别的名字会被拒绝。

## 容器怎么选

| 想要 | 用什么 |
| --- | --- |
| 竖着排 | `VBoxContainer`（配 `theme_override_constants/separation`） |
| 横着排 | `HBoxContainer` |
| 网格（背包、卡牌） | `GridContainer` + `columns` |
| 留边距 | `MarginContainer` + 四个 `margin_*` 主题常量 |
| 叠放（背景+内容） | `PanelContainer` 或直接 `Control` 加锚点 |
| 需要在两种极端尺寸间自适应 | 外层容器 + 子节点 `size_flags_horizontal=3`（expand+fill） |

`size_flags` 是本仓库里最容易漏的一步：容器里的子节点不设 expand 就只会挤在左上角。血条、标签这类"应该占满剩余宽度"的东西，必须 `size_flags_horizontal=3`。

## 主题：一份资源管全局

散着写 `theme_override_colors/font_color` 是最贵的做法：改一次配色要改几十处。正确顺序：

1. `theme.mutate create=true path="res://ui/theme.tres"` 建主题资源
2. 按类型批量写：`operations=[{"op":"color","type":"Label","name":"font_color","value":"#e8f0ff"},{"op":"stylebox","type":"Button","name":"normal","properties":{"bg_color":"#1c2233","corner_radius_top_left":8,...}}]`
3. 在项目设置里挂上 `gui/theme/custom` = `res://ui/theme.tres`，全局生效
4. 个别控件才用 `theme_override_*`

`theme.query path=... include_values=true` 先读现状：已有的 `Button/normal`、`Label/font_color` 会被继承，重复定义只会覆盖不会叠加，所以改之前先看清有哪些类型。

圆角、描边、阴影都在 `StyleBoxFlat` 上：`corner_radius_*`、`border_width_*`、`shadow_size`、`shadow_color`、`content_margin_*`。这些不是控件属性，写错地方会被忽略。

## 字体与中文

默认字体对中文覆盖不全，出现豆腐块不是渲染 bug。做中文 UI 时：

1. 把 TTF/OTF 放进 `res://ui/fonts/`
2. `Canvas` 里写字用 `font_names` 指字体族；UI 里用主题的 `default_font`
3. 导出的位图字体不适合可缩放 UI

## 点击与输入

- 按钮要能点，`mouse_filter` 必须是 `STOP`（默认）；放在 `Control` 里被吃掉点击是最常见的"按钮没反应"。
- 一个全屏半透明遮罩会挡住所有下层点击，把它设成 `IGNORE` 或者放在正确层级。
- 游戏用键盘/手柄时，给按钮设 `focus_neighbor_*` 与 `focus_mode`，否则无法用方向键导航。

## 验收

UI 的验收必须是**看得见**的：

```
playtest.run scene="res://main.tscn" steps=[
  {"type":"wait","mode":"frames","frames":10},
  {"type":"capture","save_to":"user://shots/ui.png"},
  {"type":"command","command":"ui_state","expect":{"menu_visible":true}}
]
```

或用 `runtime.ui action=query` 读出控件树的可见状态，再 `action=click path="HUD/Menu/StartButton"` 真的点一下，断言 `menu_visible` 变 false。`ui.layout` 返回 ok 只证明节点建出来了，不证明它在屏幕内、不证明能点。

常见"看起来 ok 实际坏"的三种：控件在屏幕外（`position` 是相对父节点，不是全局）、被同层兄弟遮住（节点顺序决定绘制顺序）、`visible=false` 的父节点下所有子节点都不可见。