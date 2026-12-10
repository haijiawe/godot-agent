# g192：Shader 节点悬停中文说明

## 做什么

给 VisualShader 图的节点和节点创建列表加中文 tooltip：

- `VisualShaderEditor::_get_node_tooltip()` 按节点类型/名称查 `AddOption.description`；
- `VisualShaderGraphPlugin::add_node()` 给 `VSGraphNode` 设置 tooltip；
- 节点创建列表的 `TreeItem` 也设置 description 作为 tooltip。

节点标题、类名和搜索关键字保持英文，避免破坏脚本路径和节点类型匹配。
description 原本就以 `TTR(...)` 注册，中文词条来自现有 `zh_Hans.po`，本补丁不新增 PO 词条。

## 验证

构建 `EXIT=0`（1 分 20 秒）。本次没有自动悬停截图：VisualShader 编辑器由
`ScriptEditor` 打开，自动探针只稳定打开资源检查器；手动打开任意 VisualShader
节点悬停即可验证中文说明。

## 应用

先应用 G188–G191；本补丁只改
`modules/visual_shader/editor/visual_shader_editor_plugin.cpp/.h`。
