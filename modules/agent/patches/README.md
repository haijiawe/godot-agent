# engine/patches

v2 默认不改引擎源码；这一目录只存**必须落到上游引擎**的补丁。每个补丁配一份同名 `.md`，说明为什么不能只在 `engine/modules/agent/` 里做、改了哪几处、上游修复后怎么撤。

## 应用

在真实的 Godot 检出根目录（本机 `D:\godot-master\godot-master`）执行：

```powershell
git apply --check 'E:\GitHub\我的项目\godot-agent-v2-wt\engine\patches\g124-mtls.patch'
git apply       'E:\GitHub\我的项目\godot-agent-v2-wt\engine\patches\g124-mtls.patch'
```

补丁只改 `core/crypto` 与 `modules/mbedtls`；应用后需要重新构建引擎（`platform=windows target=editor accesskit=no d3d12=no module_agent_enabled=yes -j6`）。

## 清单

| 补丁 | 用途 | 状态 |
|---|---|---|
| `g124-mtls.patch` | 给 `TLSOptions` 增加 mTLS server 模式，供外部桥校验客户端证书 | 已应用并真机验收 |
| `g188-editor-zh-options.patch` | 让检查器枚举/标志标签走编辑器中文词条，保留原始值 | 已应用并真机验收 |
| `g189-editor-zh-pack.patch` | 补齐常用检查器枚举/窗口/导出提示词条，并让 `Signal/Profile/Pose/min/max/val` 走 `TTR` | 已应用并真机验收，需在 g188 之后 |
| `g190-editor-zh-pack2.patch` | 第二批 372 条常用检查器枚举/材质/粒子/导航/音频/字体词条，仅改 `zh_Hans.po` | 已应用并真机验收，需在 g189 之后 |
| `g191-editor-zh-terms.patch` | 70 条 Shader 数学/位运算/类型名等专业术语，仅改 `zh_Hans.po` | 已应用并真机验收，需在 g190 之后 |
| `g192-shader-node-tooltip.patch` | VisualShader 节点与节点创建列表的中文 tooltip，不改节点标题/类名 | 已构建，需在 g191 之后 |
| `g193-scene-tree-node-type.patch` | 场景树 tooltip 的内建节点类名显示中文化，不改 `get_class()`/路径/序列化 | 已构建并探针验证，需在 g192 之后 |
