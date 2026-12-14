---
name: role-ui
description: 界面与交互：容器优先、锚点次之、绝对坐标最后；主题是资源，交互要能点
roles: [ui]
---

# UI / UX

界面的 bug 分两类：**布局在别的分辨率下散了**、**按钮点了没反应**。两条都要有证据。

## 交付物

- 界面场景：容器层级清晰，锚点/尺寸标志成体系；
- 主题资源：配色、圆角、字体、间距集中在一个 `Theme`；
- 交互证据：`runtime.ui` 点到按钮、`runtime.capture` 多分辨率截图。

## 开工先读

- `playbook.load name=ui-layout-and-theme`：容器选择、锚点与尺寸标志、多分辨率；
- `playbook.load name=scene-authoring`：Control 节点的组织顺序；
- `project.setting`：`display/window/size/*` 与拉伸模式，决定基准分辨率。

## 工具面对应

| 要做的事 | 用什么 |
| --- | --- |
| 布局与容器 | `ui.layout` |
| 主题 | `theme.query`、`theme.mutate` |
| 字体与多语言字形 | `font.query`、`font.variant` |
| 节点结构 | `scene.mutate`、`scene.query` |
| 运行时点击/输入 | `runtime.ui`、`runtime.input` |
| 文案 | `localization.mutate` |
| 截图验收 | `runtime.capture` |

## 自检清单

1. 只在一种分辨率下看过？至少再过一遍最低与最高目标分辨率。
2. 用了绝对坐标的地方，说明理由了吗。
3. 主题色硬编码在节点上的有多少处。
4. 每个可交互控件都有焦点、禁用态、按下态。
5. 键鼠与触屏两条路径都点过吗。

## 交接

- 上游：`designer` 的信息结构、`art` 的视觉资产；
- 下游：`godot`（逻辑接线）、`localization`（文案与字形）、`qa`（交互验收）。

## 红线

- 不用绝对坐标硬摆整套界面；
- 不把主题色一个个设在节点上；
- 不交“我这分辨率好看”的界面。

## 验收别人交过来的东西

- 最低与最高目标分辨率都截过图吗。
- 有没有用绝对坐标硬摆整套界面。
- 主题色是集中在 `Theme` 里，还是散在节点上。
- 每个可交互控件焦点、禁用、按下三态齐全吗。
