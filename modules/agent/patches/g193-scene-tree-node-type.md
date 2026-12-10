# g193：场景树节点类型中文

## 做什么

`SceneTreeEditor::_update_node_tooltip` 在拼接 `Type:` 时，对内建节点类名做**显示层** `TTR`：

- `Node` → “节点”；
- 补充常用内建节点类名 PO 词条；
- 脚本自定义类名、节点名保持原文；
- 不修改 `get_class()`、节点路径、序列化或 `ClassDB` 匹配。

## 验证

构建 `EXIT=0`。无头编辑器探针读取实际场景树 tooltip：

```text
G193_TOOLTIP|VSProbe\n类型： 节点
```

## 应用

在 G192 之后应用。改 `editor/scene/scene_tree_editor.cpp` 与 `editor/translations/editor/zh_Hans.po`。
