# 本地补丁与上游同步清单

当前引擎版本：`4.8.stable.custom_build.616ed8269`  
当前上游同步：`8e9b4c79`（Godot 4.8-stable `doc/`，833 个类文档 + 20 个翻译）  
最近补丁恢复提交：`c9c4b5c9`（编辑器中文 hook）、`7b5bd440`（g181/g182/g192/g124）、`19be09e9`（Agent 工具插件热加载）  
上游目标：Godot `4.8-stable`

## 本地独有、不会被上游覆盖

| 内容 | 位置 | 说明 |
|---|---|---|
| Agent 模块 | `modules/agent/` | 上游没有，整目录保留 |
| Agent 工具插件热加载 | `modules/agent/plugins/`、`modules/agent/docs/296-plugin-tools.md` | 上游没有；扫描 `.agent/plugins`，加工具不重编译 |
| 更新器 | `update.ps1`、`UPDATES.md`、`agent-sync.ps1` | 引擎/Agent 二进制原子替换、回滚、延迟更新与仓库同步 |
| 氛围主题 | `editor/themes/editor_atmosphere.cpp/.h` | 新增文件 |
| 中文翻译 | `editor/translations/editor/zh_Hans.po` | 保留本地完整版，不跟随上游删除 |
| 主题移植包 | `..\theme-port\` | 引擎仓库外，升级时 overlay |

## 改到上游文件的 hook

这些文件是“上游文件 + 本地改动”，每次同步都要三方合并：

- `editor/editor_node.cpp`
- `editor/editor_node.h`
- `editor/themes/editor_theme_manager.cpp`
- `editor/settings/editor_settings.cpp`
- `editor/scene/3d/node_3d_editor_plugin.cpp`
- `editor/scene/3d/node_3d_editor_plugin.h`
- `editor/docks/dock_tab_container.cpp`

主题移植包里的 `editor-theme-hooks.patch` 就是这组文件的 diff。

## 历史补丁状态（4.8-stable 同步后）

`modules/agent/patches/` 里的补丁是历史存档，不能假设已经自动重放。

| 补丁 | 当前状态 | 备注 |
|---|---|---|
| `g124-mtls.patch` | 已重放 | `TLSOptions::server_mtls` + mbedtls 客户端证书校验，`G124_MTLS=PASS` |
| `g181-dock-side-lock.patch` | 已重放 | `EditorDock` 侧边锁定 API + 检查器/动画拖拽数据；Agent Dock 固定右栏 |
| `g182-os-file-drop.patch` | 已重放 | `EditorNode::_dropped_files` 先询问可见 Dock，Agent Dock 接管本机文件 |
| `g183-sprite-frame-animation.patch` | 已重放 | 拖拽元数据，`c9c4b5c9` |
| `g183-visual-shader-drag.patch` | 已重放 | 拖拽节点名/分类，`c9c4b5c9` |
| `g188-editor-zh-options.patch` | 已重放 | 检查器枚举/标志中文，`c9c4b5c9` |
| `g189-editor-zh-pack.patch` | 代码已重放 | 导出/骨骼/检查器中文，`c9c4b5c9` |
| `g190-editor-zh-pack2.patch` | PO 词条已保留 | 纯翻译补丁，无需重放代码 |
| `g191-editor-zh-terms.patch` | PO 词条已保留 | 纯翻译补丁 |
| `g192-shader-node-tooltip.patch` | 已重放 | 节点标题/创建菜单显示 `TTR` 描述，中文词条复用现有 PO |
| `g193-scene-tree-node-type.patch` | 已废弃 | 由 g194 的 fallback 表取代 |
| `g194-editor-hover-zh.patch` | 已重放 | 场景树/主题/字体中文悬停，`c9c4b5c9` |
| `g195-font-family-menu-zh.patch` | 已重放 | 字体族菜单中文，`c9c4b5c9` |
| `g196-font-menu-pure-zh.patch` | 已重放 | 字体族菜单纯中文，`c9c4b5c9` |
| `g197-agent-dock-i18n.patch` | PO 词条已保留 | Agent UI 1,800 条翻译仍在 PO 中 |

## 未同步的数据

- `doc/classes/*.xml`：类参考文档未全量搬，F1 帮助可能滞后
- `AUTHORS.md`、`CHANGELOG.md`、`DONORS.md`、`thirdparty/README.md`：本次未下载
- 上游 `zh_Hans.po` 的大段删除/重排：有意不跟随

## 下次更新顺序

1. 先备份并提交当前工作树，打 tag
2. 取上游 stable tag，生成差异清单
3. 本地没改过的文件直接覆盖
4. 上表 hook 文件走三方合并
5. 按上表逐条恢复历史补丁，不能默认“已经在了”
6. 构建，跑 `verify.ps1 -Full`、G166、G157、G161
7. 1536 / 1280 / 1920 三档截图
8. 文档、翻译、代码分提交

## 教训

`8d834b38` 基线里已经包含历史补丁，所以“相对基线没改动”不等于“上游原样”。同步时如果直接拿 stable 覆盖，会把这些基线补丁一起冲掉。以后判断是否覆盖，必须同时看 `modules/agent/patches/` 和本清单，不能只看 `git diff baseline..HEAD`。

