# 199 — G191 专业术语中文化

## 背景

G190 还剩 169 个标签，其中 61 个是 VisualShader 数学函数，6 个是类型/执行模式，
还有颜色转换与纹理类型名。按“专业术语也要汉化”的要求，G191 再补 **70 条**：

- 三角函数/双曲函数：`Sin`→正弦、`ASinH`→反双曲正弦、`ATan2`→双参数反正切；
- 数值函数：`Floor`→向下取整、`RoundEven`→银行家舍入、`InverseSqrt`→平方根倒数；
- 位运算：`Bitwise AND`→按位与、`Bitwise Left Shift`→左移、`Bitwise NOT`→按位取反；
- 向量/矩阵：`Normalize`→归一化、`Cross`→叉积、`Transpose`→转置、`Scalar`→标量；
- 类型/模式：`bool`→布尔、`float`→浮点、`vector2`→二维向量、`pose`→姿态、
  `process`→处理、`physics_process`→物理处理；
- 颜色/纹理：`HSV2RGB`→HSV 转 RGB、`LinearToSRGB`→线性转 sRGB、
  `Texture2D`→二维纹理、`SamplerPort`→采样器端口、`NormalMap2D`→2D 法线贴图；
- 其他：`Inf`→无穷大、`NaN`→非数、`Sum`→求和、`3DOF`→3 自由度、`AStar`→A* 算法。

只改 `zh_Hans.po`，不改代码、属性值或行为。

## 剩余 99 个

这些不是“可读英文”，而是符号、标准名或专有名，继续保留：

- 42 个纯数字/单位（`1024`、`12 dB`、`16-Bit`）；
- 19 个坐标轴/UV（`+X`、`XYZ`、`UV1`、`W`）；
- 17 个数学符号表达式（`A + B`、`A x B`、`a == b`）；
- 21 个标准/专有名：`ACES`、`AgX`、`FSR`、`FXAA`、`SMAA`、`MetalFX`、`HSV`、`RGB`、
  `sRGB`、`OKHSL`、`Oklab`、`Quite OK Audio`、`IMA ADPCM`、`Burley`、`Lambert`、
  `Reinhard`、`SchlickGGX`、`Alpha`、`Round`。

`Round` 同时出现在 VisualShader（四舍五入）和 Line2D（圆角），单一 msgid 无法区分，
保留英文避免误译；`Alpha` 是通道名，也保留。

## 验证

- 构建 `EXIT=0`，1 分 51 秒。
- 真机材质检查器：截图为 `docs/evidence/g191/material-zh.png`；材质分组“透明/着色/顶点颜色/
  反照率/金属度/粗糙度/自发光……”均为中文。
- 探针读取材质枚举：混合模式选项为 `混合、添加、减去、相乘、预乘 Alpha`，自发光操作为
  `添加、相乘`。
- 补丁 `engine/patches/g191-editor-zh-terms.patch`：`git apply --check` 返回 0，
  应用后按换行归一化与当前源文件完全一致。

## 应用顺序

```powershell
cd D:\godot-master\godot-master
git apply 'E:\GitHub\我的项目\godot-agent-v2-wt\engine\patches\g188-editor-zh-options.patch'
git apply 'E:\GitHub\我的项目\godot-agent-v2-wt\engine\patches\g189-editor-zh-pack.patch'
git apply 'E:\GitHub\我的项目\godot-agent-v2-wt\engine\patches\g190-editor-zh-pack2.patch'
git apply 'E:\GitHub\我的项目\godot-agent-v2-wt\engine\patches\g191-editor-zh-terms.patch'
```

本补丁只改 `zh_Hans.po`，可与前面的代码补丁分开撤除。
