# G196：字体族菜单去掉多余英文

## 问题

G195 把通用字体族菜单改成了 `无衬线字体（Sans-Serif）`。用户要求界面不要出现多余英文，除非是重要标识。字体族的英文值已经由 `item_metadata` 保存，菜单文字里的英文括号是重复信息。

## 改动

`editor/scene/gui/font_config_plugin.cpp`：

- 前五项菜单文字改为纯中文：`无衬线字体`、`衬线字体`、`等宽字体`、`装饰字体`、`手写字体`。
- 删除这五项重复的英文 tooltip。
- 英文原值继续保存在 `set_item_metadata()` 中，选择时仍写入 `Sans-Serif`、`Serif`、`Monospace`、`Fantasy`、`Cursive`。
- 系统字体名（`Arial`、`Bahnschrift` 等）是字体专名，保持原名。

## 验证

构建 `EXIT=0`，耗时 0:53。

真实编辑器打开 `SystemFont.font_names` 的 `Add Element` 菜单，菜单项文字、metadata 和选择结果：

```text
G195_ITEM|0|无衬线字体|Sans-Serif
G195_ITEM|1|衬线字体|Serif
G195_ITEM|2|等宽字体|Monospace
G195_ITEM|3|装饰字体|Fantasy
G195_ITEM|4|手写字体|Cursive
G195_RESULT|["Sans-Serif", "Sans-Serif"]
G195_RESULT_SYSTEM|["Sans-Serif", "Sans-Serif", "Arial"]
```

- 菜单里不再出现 `Sans-Serif` 等英文括号。
- 选择第一项后写入 `Sans-Serif`，不是中文。
- 选择系统字体 `Arial` 后写入 `Arial`。
- 菜单尺寸仍为 `305×1020`，97 项，没有撑破或错位。
- 证据：`docs/evidence/g196/font-menu-zh.png`、`font-menu-zh-top.png`、`font-menu.txt`。

## 影响审查

- 只改菜单显示文字，不改 `SystemFont` 资源、`font_names` 值、字体解析和菜单 ID。
- 英文底层值仍可用；代码、配置和已有资源不需要迁移。
- 系统字体专名保留英文，否则无法选中对应字体。
- 节点类名、路径、模型名、ID 等仍按原规则保留英文；它们属于重要标识，不是装饰性英文。
- 没有改 AgentDock 插件、权限、工具分发或序列化。

## 限制

- 只覆盖五个通用字体族；系统字体名不翻译。
- 这是编辑器 UI 补丁，上游正式中文化后按 `engine/patches/g196-font-menu-pure-zh.md` 撤回。
