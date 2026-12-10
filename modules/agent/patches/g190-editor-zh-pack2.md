# g190：前端中文包第二批

## 做什么

在 G189 的 161 条词条之后，给编辑器常用枚举再补 **372 条**中文：

- 350 条常用 Control/Window/材质/粒子/导航/音频/XR 及导出相关标签；
- 22 条噪声算法与色调映射名称；
- 修正 `Screen`（混合模式）为“滤色”、`Setting Default` 为“默认设置”。

只改 `editor/translations/editor/zh_Hans.po`，不改代码、属性值或序列化格式。

## 应用顺序

先应用 G188、G189，再应用本补丁；本补丁的基线是 G189 之后的 PO。

```powershell
cd D:\godot-master\godot-master
git apply --check 'E:\GitHub\我的项目\godot-agent-v2-wt\engine\patches\g188-editor-zh-options.patch'
git apply       'E:\GitHub\我的项目\godot-agent-v2-wt\engine\patches\g188-editor-zh-options.patch'
git apply --check 'E:\GitHub\我的项目\godot-agent-v2-wt\engine\patches\g189-editor-zh-pack.patch'
git apply       'E:\GitHub\我的项目\godot-agent-v2-wt\engine\patches\g189-editor-zh-pack.patch'
git apply --check 'E:\GitHub\我的项目\godot-agent-v2-wt\engine\patches\g190-editor-zh-pack2.patch'
git apply       'E:\GitHub\我的项目\godot-agent-v2-wt\engine\patches\g190-editor-zh-pack2.patch'
```

## 保留英文

VisualShader 数学函数、坐标轴、数字/单位、渲染缩写、类型名和专有名继续英文，
共 169 个标签；它们是技术标识，不属于前端可读文案。

## 撤除

只撤本补丁即可保留 G188/G189 的代码与词条。
