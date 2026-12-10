# G287 执行舞台预览换成真实场景截图

日期：2026-12-10

目标：用户指出执行舞台里的彩虹预览“质量低”，问“游戏引擎没有绘画工具么”。这一轮把测试夹具里的渐变占位图换成真实 3D 视口截图，同时把预览纹理的分辨率断言从 64×40 提到 640×400。

## 结论先说

- **没有用绘画工具**，也不是 AI 生图。新预览是 Godot 编辑器 3D 视口的真实截图裁切：左边灰盒、中间选中的 crate、右边球体，就是 `main.tscn` 里 Agent 刚改过的场景。
- 旧彩虹图 `g130_shot.png` 只有 **64×40**，是 G130/G133/G140 等图片链路的通用小图；执行舞台把它放进 148×86 的 `TextureButton`，等于把 64×40 放大，所以看起来糊。
- G273 的 mock 现在单独读 `g273_scene.png`（640×400），执行舞台用 `ignore_texture_size=true` + `STRETCH_KEEP_ASPECT_CENTERED` 显示，不再依赖 64×40 的小图。
- **只改测试夹具与断言，没有改产品渲染代码**：真实会话里预览本来就来自编辑器视口截图，不存在“产品用彩虹图”的问题。
- G273 headless 与 headful 均 PASS；headful 新截图在 `docs/evidence/g287/`。

## 改动

| 文件 | 改动 |
|---|---|
| `tests/fixtures/g126-project/g273_scene.png` | 新增：从 `g285-execution-stage.png` 的 3D 视口区域裁切 640×400，保留真实场景、选中框和 gizmo |
| `tests/g126_plan_repair.py` | `g273-visual` mock 的第 4 步从 `res://g130_shot.png` 改为 `res://g273_scene.png` |
| `tests/fixtures/g126-project/addons/g126_probe/plugin.gd` | 图片卡路径、舞台详情断言改为 `g273_scene.png`；预览纹理断言从 `[64,40]` 改为 `[640,400]` |

`g130_shot.png` 仍保留给 G130/G133/G140 等既有图片链路，避免把“小图缓存/预览”测试一起改掉。

## 验证

| 项目 | 结果 |
|---|---|
| G273 headless | `G273_RESULT=PASS` |
| G273 headful | `G273_VISUAL_EXECUTION=PASS`、`G273_RESULT=PASS` |
| `tools/check.py` | 通过 |

headful 截图：

- `g287-execution-stage.png`：执行舞台，预览已显示真实 crate 场景。
- `g287-execution-stage-crop.png`：右栏 2 倍裁切，便于看清预览细节。
- `g287-execution-theater.png`：三列执行剧场，3D crate 与节点框。
- `g287-execution-theater-2d.png`：2D 剧场，蓝色矩形与棕色多边形。
- `g287-execution-stage-inline.png`、`g287-agent-stage.png`：Dock 内联舞台与 Agent 舞台。

## 游戏引擎有没有绘画工具？

有，但分三层，和“绘画软件”不是一回事：

1. **2D 绘制 API**：`CanvasItem._draw()` 提供 `draw_line`、`draw_circle`、`draw_rect`、`draw_polygon`、`draw_texture` 等；节点层面有 `Line2D`、`Polygon2D`、`ColorRect`、`TileMap`。
2. **像素级图像 API**：`Image` 能创建、填充、改像素、缩放、翻转、保存 PNG/JPG/WebP；项目里的 `image.mutate` 就是这层，支持 `fill`、`fill_rect`、`set_pixels`、`resize`、`save`。
3. **3D 造型与材质**：`CSGBox3D`、`MeshInstance3D`、`PrimitiveMesh`、`Material`、`ShaderMaterial` 可以搭几何体和材质，但不是“画一张原画”。

它没有内置的“AI 绘画模型”或 Photoshop 式笔刷。要让 Agent 生成好看的角色/场景，正确路线是：导入美术资源、用 `image.mutate` 做像素级加工，或接外部生图模型；只靠 `draw_rect` / `CSGBox3D` 只能得到原型级画面。

## 相关证据

- `docs/evidence/g286/README.md`：场景读取守卫与“没有用绘画工具”的原始说明。
- `docs/evidence/g285/g285-execution-stage.png`：旧彩虹预览截图。
- `docs/evidence/g287/g287-execution-stage.png`：新真实预览截图。
