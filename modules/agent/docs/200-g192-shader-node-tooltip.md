# 200 — G192 Shader 节点悬停中文说明

## 背景

Shader 图里的节点标题（`FloatFunc`、`ColorFunc`、`Texture2D`）来自
`VisualShaderNode::get_caption()`，是节点类型标识；上游没有把它们交给 `TTR`，
节点创建列表的 `AddOption::name` 也是直接 `set_text`。因此标题保持英文，
但节点本身有中文描述，可以作为悬停提示显示。

## 改动

- `VisualShaderEditor::_get_node_tooltip()`：按 `AddOption::type` 和 `name` 找到
  节点对应的 `description`；这些 description 在注册时已经用 `TTR(...)` 处理，
  例如 `Float function.` → “浮点函数。”。
- `VisualShaderGraphPlugin::add_node()`：给 `VSGraphNode` 设置
  `set_tooltip_text()`；鼠标停在节点上即显示中文说明。
- 节点创建列表的 `TreeItem` 也设置同一份 description 作为 tooltip。
- 不修改 `get_caption()`、不重命名节点类、不影响脚本里的节点类型名和搜索关键字。

## 验证

- 构建 `EXIT=0`，耗时 1 分 20 秒。
- 本次只加 tooltip 数据通路，没有改节点创建/连接/序列化逻辑。
- 真机悬停截图未采集：视觉着色器编辑器由 `ScriptEditor` 打开，当前自动探针
  只能打开资源检查器，不能稳定切到 Shader 图；手动打开任意 VisualShader 节点
  悬停即可看到中文说明。

## 应用

补丁基于当前 `D:\godot-master` 的 `visual_shader_editor_plugin.cpp/.h`，应用在
G191 语言包之后；只改编辑器 tooltip，不依赖 PO 新增词条。
