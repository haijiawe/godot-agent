---
name: godot-docs
description: 官方 Godot 4.4 文档精选离线副本（18 篇）：GDScript 语言与风格、场景与节点、场景 vs 脚本、资源、信号、输入、物理、动画树、UI 容器、锚点、多分辨率、导入管线、存档、性能、导出、TileSet
roles: godot, engine-dev, tech-art, program-lead, performance, ui, qa
---

# Godot 官方文档（离线副本）

这是 Godot 官方手册里**讲判断**的那部分——惯用法、取舍、为什么这样做。它不替代 API 签名查询。

## 先读哪一篇

| 要做的事 | 读这篇 |
| --- | --- |
| 写/改 GDScript，语法不确定 | `reference/gdscript-basics.md` |
| 命名、缩进、常量、类型标注风格 | `reference/gdscript-style-guide.md` |
| 节点之间怎么通信、要不要用信号 | `reference/signals.md` |
| 场景与节点怎么组织、实例化与 owner | `reference/nodes-and-scenes.md` |
| 该拆成场景还是拆成脚本 | `reference/scenes-versus-scripts.md` |
| 自定义 Resource、数据驱动配置 | `reference/resources.md` |
| 输入映射、InputEvent、按键/鼠标/手柄 | `reference/input-examples.md` |
| 2D/3D 物理体怎么选、区域与层 | `reference/physics-introduction.md` |
| 角色移动（CharacterBody2D）标准写法 | `reference/character-body-2d.md` |
| AnimationTree、状态机、混合 | `reference/animation-tree.md` |
| UI 布局：容器嵌套与尺寸 | `reference/ui-containers.md` |
| 锚点、offset、拉伸关系 | `reference/size-and-anchors.md` |
| 分辨率、拉伸模式、像素风对齐 | `reference/multiple-resolutions.md` |
| `.import`、导入器、源文件与产物 | `reference/import-process.md` |
| 存档：用户数据、加密、版本迁移 | `reference/saving-games.md` |
| 卡顿、批次、对象池、性能优先级 | `reference/general-optimization.md` |
| 导出预设、平台、签名 | `reference/exporting-projects.md` |
| TileSet 与地形（terrain）设置 | `reference/using-tilesets.md` |

按需读一篇即可，读完再动手；不要把整包正文一次读完，那会把上下文预算烧光。

## 三条硬规矩

1. **签名以引擎为准，不以文档为准。** 这份文档是 4.4 stable，本仓库是 4.8-dev。任何方法名、参数名、默认值，先在 `engine.classdb`（或 `specs/`）里确认，再写代码或调用。文档用来回答"该不该这么做"，不用来回答"参数叫什么"。
2. **文档里的编辑器操作不是工具调用。** 手册讲的是人点菜单；在这套工具面里对应的是 `scene.mutate`、`ui.layout`、`animation.*`、`tilemap.*` 等。读文档得到的结论必须落成工具调用序列，落不下去就说明还缺信息。
3. **本仓库自己的规程优先。** 顺序、参数填法、会静默失败的地方，写在 `playbook.load` 的领域手册里；文档与手册冲突时以手册为准，并把冲突报出来。

## 边界

- 只覆盖教程/最佳实践，不含类参考（类参考请用 `engine.classdb`）。
- 不含 C#、GDNative/C++ 扩展、移动/主机平台部署细节。
- 正文来自 `docs.godotengine.org/en/stable`，由 `tools/fetch-godot-docs.py` 抓取；要更新就改那个脚本里的页面清单后重跑，不要手改 `reference/`。
- 许可是 **CC BY 3.0**（不是本仓库的 MIT），署名见同目录 `ATTRIBUTION.md`；对外分发时这个文件必须跟着走。