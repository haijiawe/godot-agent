# 引擎侧改动清单

> 注意：2026-12-11 同步 Godot `4.8-stable` 后，下表中的历史补丁**不保证仍在当前源码里**。
> 当前实际 hook 和历史补丁状态以仓库根目录 `LOCAL_PATCHES.md` 为准；本文件只作为补丁存档索引。

本目录是单仓库 Godot + Agent 的产品树。下面这些补丁**最初已经打进引擎源码**，不是构建时逐次 `git apply` 的步骤；`patches/*.patch` 只作为历史存档，用于回溯和将来对齐上游时比对。

## 已落地

| 补丁 | 改到的引擎文件 | 用途 |
|---|---|---|
| `g124-mtls.patch` | `core/crypto/crypto.h/.cpp`、`modules/mbedtls/tls_context_mbedtls.h/.cpp` | 外部桥 mTLS 服务端模式 |
| `g181-dock-side-lock.patch` | `editor/docks/editor_dock.h/.cpp`、`editor_dock_manager.cpp`、`dock_tab_container.cpp`、`editor/inspector/editor_inspector.cpp`、`editor/animation/animation_track_editor.cpp` | 智能体 dock 侧边锁定、拖拽数据 |
| `g182-os-file-drop.patch` | `editor/docks/editor_dock.h`、`editor_dock_manager.h`、`editor/editor_node.cpp` | 操作系统文件拖进智能体 dock |
| `g183-sprite-frame-animation.patch` | `editor/scene/sprite_frames_editor_plugin.cpp` | SpriteFrames 拖拽带动画名 |
| `g183-visual-shader-drag.patch` | `modules/visual_shader/editor/visual_shader_editor_plugin.cpp` | VisualShader 拖拽带节点名/分类 |
| `g188-editor-zh-options.patch` | `editor/inspector/editor_properties.cpp`、`editor/translations/editor/zh_Hans.po` | 检查器枚举/标志中文显示 |
| `g189-editor-zh-pack.patch` | `editor_properties.cpp`、`editor_export_platform_apple_embedded.cpp`、`bone_map_editor_plugin.cpp`、`skeleton_3d_editor_plugin.cpp`、`zh_Hans.po` | 编辑器中文包补齐 |
| `g190-editor-zh-pack2.patch` | `editor/translations/editor/zh_Hans.po` | 第二批 372 条词条 |
| `g191-editor-zh-terms.patch` | `editor/translations/editor/zh_Hans.po` | 70 条专业术语 |
| `g192-shader-node-tooltip.patch` | `modules/visual_shader/editor/visual_shader_editor_plugin.cpp` | Shader 节点中文悬停 |
| `g194-editor-hover-zh.patch` | `editor/scene/gui/font_config_plugin.cpp`、`theme_editor_preview.cpp`、`editor/scene/scene_tree_editor.cpp` | 场景树/主题/字体族中文悬停与回退表 |
| `g195-font-family-menu-zh.patch` | `editor/scene/gui/font_config_plugin.cpp` | 字体族菜单中文（带英文 metadata） |
| `g196-font-menu-pure-zh.patch` | `editor/scene/gui/font_config_plugin.cpp` | 字体族菜单纯中文 |
| `g197-agent-dock-i18n.patch` | `editor/translations/editor/zh_Hans.po` | Agent 全部用户可见词条（英文 msgid + 中文 msgstr，1,800 条静态 `TTR`） |

## 未应用

| 补丁 | 原因 |
|---|---|
| `g193-scene-tree-node-type.patch` | 与 `g194` 同一处；当前用 `g194` 的场景树类型中文回退表，`g193` 不再应用 |

## 对齐上游时的顺序

`g124 → g181 → g182 → g183×2 → g188 → g189 → g190 → g191 → g192 → g194 → g195 → g196 → g197`；`g193` 跳过。每个补丁应用后单独提交，升级 Godot 时按 commit 逐个 rebase，冲突只可能落在这 13 个文件族里。
