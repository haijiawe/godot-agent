# g189：编辑器前端中文包补齐

## 为什么必须改上游

G188 只覆盖了检查器枚举翻译 helper 和 45 条常用词条。用 ClassDB 属性 hint 探针盘点，
编辑器中 837 个枚举/标志标签仍有 645 个在 `zh_Hans.po` 里没有词条；这些显示文本直接来自
ClassDB 属性 hint，Agent 模块改不到。另有 `Signal: `、`Profile`、`Pose Enabled`、
粒子 `min/max/val` 是直接写在 `editor/` 的英文标签，必须包 `TTR` 才会查词条；
Apple 导出进度用字符串拼接，也必须改成带 `%s` 的格式串才能翻译。

## 改动

- `editor/translations/editor/zh_Hans.po` 追加 161 条：Control/Window/Viewport/
  Camera/TextureRect/ProgressBar/TileSet/LineEdit 等常用枚举与标志，
  `Toggle Load as Placeholder`、Android SDK、导出模板、视觉着色器错误，
  以及 `Signal/Profile/Pose Enabled/min/max/val`。
- `editor/inspector/editor_properties.cpp`：`Signal: ` 前缀走 `TTR`。
- `editor/export/editor_export_platform_apple_embedded.cpp`：
  `Exporting for ` 拼字符串改为 `vformat(TTR("Exporting for %s..."), get_name())`。
- `editor/scene/3d/bone_map_editor_plugin.cpp`、`skeleton_3d_editor_plugin.cpp`、
  `editor/scene/particle_process_material_editor_plugin.cpp`：直接英文标签包 `TTR`。

只改显示文本；属性值、序列化值、导出行为不变。类名、协议名、`ACES/PSSM/MSAA` 等
技术标识继续保留英文。

## 应用顺序

先应用 `g188-editor-zh-options.patch`，再应用本补丁；`editor_properties.cpp` 的 hunk
以 G188 的翻译 helper 为上下文。

```powershell
cd D:\godot-master\godot-master
git apply --check 'E:\GitHub\我的项目\godot-agent-v2-wt\engine\patches\g188-editor-zh-options.patch'
git apply       'E:\GitHub\我的项目\godot-agent-v2-wt\engine\patches\g188-editor-zh-options.patch'
git apply --check 'E:\GitHub\我的项目\godot-agent-v2-wt\engine\patches\g189-editor-zh-pack.patch'
git apply       'E:\GitHub\我的项目\godot-agent-v2-wt\engine\patches\g189-editor-zh-pack.patch'
```

## 撤除

删除本补丁的代码 hunk，保留 PO 词条即可；G188 helper 不依赖本补丁。
