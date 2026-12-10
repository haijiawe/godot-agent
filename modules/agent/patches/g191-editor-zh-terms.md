# g191：专业术语中文化

## 做什么

在 G190 之后继续补 **70 条**专业术语，全部只改
`editor/translations/editor/zh_Hans.po`：

- Shader 数学/位运算：`Sin`→正弦、`ATan2`→双参数反正切、`RoundEven`→银行家舍入、
  `Bitwise AND`→按位与、`Cross`→叉积；
- 类型/模式：`bool`→布尔、`float`→浮点、`vector2`→二维向量、`pose`→姿态；
- 颜色/纹理：`HSV2RGB`→HSV 转 RGB、`LinearToSRGB`→线性转 sRGB、
  `Texture2D`→二维纹理、`SamplerPort`→采样器端口；
- 其他：`Inf`→无穷大、`NaN`→非数、`Sum`→求和、`3DOF`→3 自由度、`AStar`→A* 算法。

不改变属性值、序列化格式和运行行为。

## 保留 99 个

纯数字/单位、坐标轴/UV、数学符号表达式，以及 `ACES`、`AgX`、`FSR`、`FXAA`、`SMAA`、
`MetalFX`、`HSV`、`RGB`、`sRGB`、`OKHSL`、`Oklab`、`Quite OK Audio`、`IMA ADPCM`、
`Burley`、`Lambert`、`Reinhard`、`SchlickGGX`、`Alpha`、`Round`。
`Round` 在 VisualShader 和 Line2D 中含义不同，单一词条无法区分，保留英文。

## 应用顺序

先应用 G188、G189、G190，再应用本补丁；本补丁的基线是 G190 之后的 PO。

```powershell
cd D:\godot-master\godot-master
git apply --check 'E:\GitHub\我的项目\godot-agent-v2-wt\engine\patches\g191-editor-zh-terms.patch'
git apply       'E:\GitHub\我的项目\godot-agent-v2-wt\engine\patches\g191-editor-zh-terms.patch'
```
