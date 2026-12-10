# 198 — G190 前端中文包第二批

## 背景

G189 后，ClassDB 枚举探针里仍有 541 个标签没有词条。G190 继续按“用户可读的翻，技术标识保留”处理：

- 新增 `zh_Hans.po` 词条 **372 条**：350 条常用枚举/标志/窗口/材质/粒子/导航/音频/XR 及导出提示，22 条噪声算法与色调映射名称。
- 顺手修正两条已有词条的歧义：`Screen` 由“屏幕”改为“滤色”（混合模式），`Setting Default` 由“设置默认”改为“默认设置”。
- 不新增 C++ 代码，不改变属性值、序列化格式和导出行为。

## 覆盖范围

- Control/Window/Viewport：`Absolute`、`Fractional`、`Integer`、`Accessibility`、`Assertive/Polite`、锚点/尺寸标志相关。
- BaseMaterial3D/Label3D/GeometryInstance3D：`Alpha Scissor`、`Alpha Hash`、`Depth Pre-Pass`、`Double-Sided`、`Shadows Only`、`Per-Pixel`、`Per-Vertex`、`Write Depth Fail` 等。
- 粒子/网格/导航：`At Collision`、`Hide On Contact`、`Directed Points`、`Sphere Surface`、`Mesh Instances`、`Static Colliders`、`Root Node Children`、`Watershed`、`Voxel` 等。
- 音频/动画：`Clip`、`LoFi`、`Overdrive`、`Wave Shape`、`Stereo`、`Surround`、`Stream`、`Sample`、`Sine`、`InOut/OutIn` 等。
- 字体/文件对话框/XR：`Bold`、`Italic`、`LCD Subpixel`、`Open Any`、`Open Files`、`Thumbnails`、`Upper Body`、`Conform to controller` 等。
- 噪声/色调映射：`Perlin`、`Simplex`、`Cellular`、`FBM`、`Filmic`、`Lambert Wrap` 等。

## 剩余 169 个

这些是刻意保留的技术标识，不按“用户可读英文”处理：

- 61 个 VisualShader 数学/变换函数（`Sin`、`Cos`、`A + B` 等）；
- 42 个纯数字/单位（`1024`、`12 dB`、`16-Bit` 等）；
- 19 个坐标轴/UV（`+X`、`XYZ`、`UV1` 等）；
- 17 个缩写/产品名（`ACES`、`AgX`、`FSR`、`FXAA`、`SMAA`、`MetalFX`、`AStar` 等）；
- 6 个类型/执行模式（`bool`、`float`、`vector2`、`pose`、`process`、`physics_process`）；
- 24 个类型/专有名（`Texture2D`、`Normal3D`、`Alpha`、`Burley`、`Lambert`、`Reinhard`、`SchlickGGX` 等）。

## 验证

- 构建：`scons platform=windows target=editor accesskit=no d3d12=no module_agenthost_enabled=no module_agent_enabled=yes -j6`，`EXIT=0`，第二次增量 20.8s。
- 真机探针选中 `HUD/Panel`：检查器显示“布局模式：非受控”“锚点预设：左上”；`focus_mode` 的选项组为 `无、点击、全部、无障碍`，证明 `Accessibility` 词条已生效。
- 截图：`docs/evidence/g190/control-zh.png`。
- 补丁 `engine/patches/g190-editor-zh-pack2.patch` 在临时仓库验证：基于 G189 后 PO，`git apply --check` 返回 0，应用后按换行归一化与当前 `D:\godot-master` 源文件完全一致。

## 应用顺序

```powershell
cd D:\godot-master\godot-master
git apply 'E:\GitHub\我的项目\godot-agent-v2-wt\engine\patches\g188-editor-zh-options.patch'
git apply 'E:\GitHub\我的项目\godot-agent-v2-wt\engine\patches\g189-editor-zh-pack.patch'
git apply 'E:\GitHub\我的项目\godot-agent-v2-wt\engine\patches\g190-editor-zh-pack2.patch'
```

本补丁只改 `editor/translations/editor/zh_Hans.po`，可与 G188/G189 的代码补丁分开撤除。
