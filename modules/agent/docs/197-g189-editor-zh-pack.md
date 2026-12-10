# 197 — G189 前端中文包补齐

## 背景

G188 只补了 `Label` 检查器实际用到的 45 条枚举/标志词条。用户要求继续看前端还有哪些可汉化，
所以这轮不再靠逐页截图猜，而是先用 ClassDB 属性 hint 探针盘点编辑器枚举：

- 324 个唯一的枚举/标志 `hint_string`；
- 837 个去重后的标签；
- 与 `editor/translations/editor/zh_Hans.po` 比对，645 个没有词条。

645 个里大量是 `ACES`、`PSSM`、`MSAA`、VisualShader 函数名这类技术标识，按约定继续英文；
其余常用节点、控件、窗口、导出提示补成中文。

## 改动

### 1. 语言包

`editor/translations/editor/zh_Hans.po` 追加 161 条：

- `Control`：布局模式 `Anchors/Container/Uncontrolled`、语言方向、鼠标过滤器、
  鼠标指针形状、焦点模式、进程模式。
- `Window/SubViewport`：窗口模式、初始位置、内容缩放、更新模式。
- `TextureRect/TextureProgressBar/ProgressBar`：适应模式、填充方向、进度条填充。
- `Camera2D/Camera3D`：拖动中心、固定左上、视锥、保持宽高。
- `TileSet`：方形/等距/六边形/菱形/堆叠/阶梯及偏移。
- `LineEdit/Button/ItemList/Tree`：虚拟键盘类型、文本溢出、选择模式。
- `Viewport/Light2D/DirectionalLight3D/Environment`：MSAA/调试视图、阴影分割、灯光模式。
- `Node3D`：欧拉/四元数/基矩阵。
- 导出/Android SDK/视觉着色器错误，以及场景树 `Toggle Load as Placeholder`。

### 2. 直接英文标签

- `editor/inspector/editor_properties.cpp`：`Signal: ` 前缀走 `TTR`。
- `editor/scene/3d/bone_map_editor_plugin.cpp`：`Profile` 走 `TTR`。
- `editor/scene/3d/skeleton_3d_editor_plugin.cpp`：`Pose Enabled` 走 `TTR`。
- `editor/scene/particle_process_material_editor_plugin.cpp`：`min/max/val` 走 `TTR`。
- `editor/export/editor_export_platform_apple_embedded.cpp`：导出进度从字符串拼接改为
  `vformat(TTR("Exporting for %s"), get_name())`，否则翻译表永远匹配不到。

只翻译显示文本，属性值、`item_metadata`、`.tscn/.tres` 序列化值和导出行为都不变。
补丁：`engine/patches/g189-editor-zh-pack.patch`，需在 G188 之后应用。

## 验证

- 构建：`scons platform=windows target=editor accesskit=no d3d12=no module_agenthost_enabled=no module_agent_enabled=yes -j6`，
  `EXIT=0`，22.2s。
- 真窗口：`Panel` 检查器的“布局模式”显示“非受控”，`Label` 检查器仍保持 G188 的中文。
- `tests/g188_default_tier.py`：`G188_WRITE_PASS`、`G188_READ-ONLY_PASS`。
- `tests/g166_workbench_layout.py`：`G166_CHECKS=52`。
- `tests/g75_cards.py`：`G75_RESULT=PASS`。
- `tools/check.py`：123 tools / 12 capabilities，`checks: OK`。
- 补丁在临时仓库验证：先 `g188` 再 `g189`，两次 `git apply` 均返回 0。

证据：`docs/evidence/g189/control-inspector-zh.png`。

## 明确未做

- 不翻译类名、节点名、工具名、模型 ID、路径、URL、协议字段和 `ACES/PSSM/MSAA` 等技术标识。
- 645 个缺失枚举标签没有全部机械翻译；优先覆盖常用节点/控件，剩余按实际页面继续补。
- 不改变 Agent 默认 `write` 权限、插件加载行为或任何序列化格式。
