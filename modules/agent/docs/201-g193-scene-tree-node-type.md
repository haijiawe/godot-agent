# G193：场景树节点类型中文（显示层）

## 问题

场景树里悬停节点时，tooltip 的第二行是 `类型：Node`。`类型：` 已经是中文，剩下的 `Node` 是引擎内建类名。用户希望这一类提示尽量显示中文，但类名本身必须保留英文，不能影响脚本、节点路径和序列化。

## 改动

只改 `SceneTreeEditor::_update_node_tooltip` 的显示文本：

```cpp
StringName custom_type = EditorNode::get_singleton()->get_object_custom_type_name(p_node);
String type_name = custom_type != StringName() ? String(custom_type) : p_node->get_class();
if (custom_type == StringName()) {
    // Display-only localization: keep the real class name for scripts and paths.
    type_name = TTR(type_name);
}
tooltip += "\n" + TTR("Type:") + " " + type_name;
```

规则：

- 内建类名走 `TTR`，显示层翻译；`Node` 在现有 PO 中已经译为“节点”。
- 脚本自定义类名（`custom_type`）不翻译，避免把用户自己的类型名当成词条。
- 节点名（第一行 `VSProbe`）不翻译；它是用户命名，不是类型。
- 补充 23 个常用内建节点类名（`Node2D`、`Node3D`、`Camera3D`、`AnimationPlayer`、`Panel`、`Label`、`Control`、`CharacterBody3D`、`MeshInstance3D` 等），没有词条的类名自动回退英文。

## 验证

构建 `EXIT=0`，耗时 1:38。

真机/无头编辑器探针在临时工程里打开根节点 `VSProbe`，读取实际场景树 `TreeItem` 的 tooltip：

```text
G193_TOOLTIP|VSProbe\n类型： 节点
```

证据：`docs/evidence/g193/tooltip.txt`。

## 影响审查

- **不影响运行**：`p_node->get_class()`、节点路径、脚本 `$NodePath`、场景文件和 `ClassDB` 类型匹配都没有改；改动只发生在 tooltip 字符串拼接。
- **不影响自定义类型**：带脚本自定义类名的节点仍显示原始类名，不尝试翻译。
- **没有词条不会坏**：`TTR` 找不到翻译时返回原文，最差情况回到英文。
- **性能**：tooltip 只在场景树节点创建/描述变化时拼接，额外一次 `TTR` 查找，开销可忽略。
- **范围**：只覆盖场景树节点 tooltip；检查器里的资源提示、画布选择菜单仍是原有逻辑，未顺手扩大改动面。

## 限制

`VSProbe` 这种节点名和 `Panel` 这类没有词条的类名仍会显示英文；前者按设计保留，后者可按需继续补 PO。`类型：` 后面的空格沿用原代码 `label + " " + value`，中文下会显示为“类型： 节点”。
