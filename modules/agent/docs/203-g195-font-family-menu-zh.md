# G195：字体族菜单直接显示中文

> 后续：G196 已去掉菜单文字里的英文括号，当前显示纯中文；英文值仍在 metadata 中。见 `docs/204-g196-font-menu-pure-zh.md`。

## 问题

G194 只给字体族菜单做了悬停中文，菜单项本身仍是 `Sans-Serif`、`Serif` 等英文。用户要求前五个通用字体族直接显示中文，系统字体名保持原名。

## 改动

`editor/scene/gui/font_config_plugin.cpp`：

- 前五个菜单项显示为中文 + 英文原名，例如 `无衬线字体（Sans-Serif）`。
- 每个菜单项用 `set_item_metadata()` 保存英文原值。
- `_add_font()` 先用 `get_item_index()` 把菜单 ID 映射到索引，再读取 metadata；有英文原值时写入原值，没有时才回退到菜单文字。
- 系统字体列表的每一项也写入同名 metadata，菜单文字不变。

关键点：**菜单显示中文，但写入 `SystemFont.font_names` 的永远是英文原值**。不能直接把 `get_item_text()` 当字体名，否则会把“无衬线字体（Sans-Serif）”写进字体数组，字体就失效了。

## 验证

构建 `EXIT=0`，耗时 0:28。

真实编辑器（非 headless）打开 `SystemFont` 的 `font_names`，展开 `Add Element` 菜单，读取前五项并依次选择通用族和系统字体：

```text
G195_ITEM|0|无衬线字体（Sans-Serif）|Sans-Serif
G195_ITEM|1|衬线字体（Serif）|Serif
G195_ITEM|2|等宽字体（Monospace）|Monospace
G195_ITEM|3|装饰字体（Fantasy）|Fantasy
G195_ITEM|4|手写字体（Cursive）|Cursive
G195_RESULT|["Sans-Serif", "Sans-Serif"]
G195_RESULT_SYSTEM|["Sans-Serif", "Sans-Serif", "Arial"]
```

- 选择 `无衬线字体（Sans-Serif）` 后写入的是 `Sans-Serif`，不是中文。
- 选择系统字体 `Arial` 后写入的是 `Arial`，系统字体列表仍可用。
- 菜单尺寸 `305×1020`，97 项；中文标签没有撑破菜单。
- 真实菜单纹理：`docs/evidence/g195/font-menu-zh.png`；前五项：`docs/evidence/g195/font-menu-zh-top.png`。
- 探针日志：`docs/evidence/g195/font-menu.txt`；`SCRIPT ERROR` 0 条。

## 影响审查

- 只改编辑器字体族菜单的显示层；`SystemFont` 资源、`font_names` 值和字体解析逻辑不变。
- 系统字体名（`Arial`、`Bahnschrift`、`Calibri`、`DengXian`、`KaiTi` 等）仍是原名，避免把字体专名当成可翻译词。
- 菜单项仍保留英文原名，键盘搜索仍可匹配 `Sans`、`Serif` 等；菜单 ID 和点击行为未变。
- 如果 metadata 缺失，回退到菜单文字，不会崩溃。
- 没有改 AgentDock 插件、权限、工具分发或场景序列化。

## 限制

- 只覆盖 `Sans-Serif`、`Serif`、`Monospace`、`Fantasy`、`Cursive` 五个通用族；系统字体专名不翻译。
- 这是编辑器 UI 补丁，不是 Godot 上游正式本地化；上游合并前需按 `engine/patches/g195-font-family-menu-zh.md` 撤回或重做。
