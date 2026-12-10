# 288 - G288 画布画笔：让 Agent 画素材的最小闭环

日期：2026-12-10

## 结论

Godot 有 `Image` 像素 API、`CanvasItem` 的 `draw_*` 与 `Polygon2D`/`Line2D`，但没有给 Agent 的“画布工具”。这一轮没有新增工具族，而是把现有 `image.mutate` 扩展成一支最小画笔：

```text
create -> shape 铺大形 -> stroke 描边 -> preview 看 -> undo/redo -> save
```

这样不增加工具数（仍 123），不改变团队岗位工具面，也不会把像素级 API 和人类动词混成两套。

## 为什么不是 `canvas.*`

新增 `canvas.create/stroke/...` 会多出 6 个工具，需要改 `specs`、团队包、岗位权限、快照和四端 schema。当前最小目标是验证“模型能不能画一笔、看一眼、改一笔”，不是做完整画板。`image.mutate` 已经是 `resource.write` / T2 / dry-run 的资源域入口，直接加动作成本最低，且句柄、会话隔离、确认门都复用现有实现。

## 新增动作

| 动作 | 参数 | 行为 |
|---|---|---|
| `stroke` | `points` 2..256、`color`、`thickness` 1..128、`closed` | 沿点列画圆头折线；一笔一条历史 |
| `shape` | `shape=line/rect/ellipse/polygon`、`points` 或 `rect`、`color`、`fill`、`stroke_width`、`stroke_color` | 画线、矩形、椭圆、多边形；填充+描边 |
| `preview` | `max_size` 64..1024 | 缩放后编码 PNG，返回 `preview.base64` |
| `undo` / `redo` | 无 | 回滚/重放最近一笔；最多 12 步 |

`stroke` / `shape` / `undo` / `redo` 默认带 `include_preview=true`，返回：

```json
{
  "preview": {
    "base64": "iVBORw0KGgo...",
    "mime": "image/png",
    "format": "png",
    "width": 384,
    "height": 384,
    "bytes": 12345
  },
  "preview_mime": "image/png"
}
```

这正是 `llm_protocol.cpp` 的 `extract_tool_image()` 识别的 `data.preview.base64` 形状；模型下一步会收到真实图片，而不是“操作成功”四个字。

## 实现

- 仍用 `Image` 作为画布，坐标是像素坐标，适合 64×64、128×128、256×256 的原型/像素素材。
- 线条用圆盘沿线段插值，边缘按覆盖率做 alpha 混合；椭圆/矩形/多边形填充走扫描线或包围盒，描边复用折线。
- 历史存在 `Image` 元数据 `agent_canvas_undo` / `agent_canvas_redo` 中，每项是一份 `copy_internals_from` 快照；只对 `stroke`/`shape` 生效。
- `set_pixels` / `fill` / `fill_rect` / `resize` / `flip` / `convert` 维持原有行为，不写画布历史；避免把旧的像素批处理语义偷偷改掉。
- `dry_run` 只校验参数，不画、不压历史、不改 revision。

## 验证

`tests/g288_canvas.py` 在真实引擎上跑 15 项：

- `create` 返回句柄；
- `shape` 填充矩形并返回 128×128 PNG；
- `stroke` 后画布出现黄色笔迹；
- `undo` 恢复绿色、`redo` 恢复黄色；
- `dry_run` 不落笔；
- `save` 写 `res://g288_canvas.png`；
- 无效句柄拒绝。

结果：`G288_RESULT=PASS passed=15 failed=0`。

演示素材 `docs/evidence/g288/g288-slime.png` 是同一套动作画的 256×256 史莱姆：椭圆身体 + 双眼 + 嘴 + 高光，全部由 `shape`/`stroke` 生成，没有用外部生图模型。

真实模型也跑通了同一条链路：`tests/g288_real_canvas.py` 让 `trae-cn/deepseek-v4.1-flash-max` 自己画 64×64 史莱姆，8 步 / 11 次工具调用 / 2 张预览进入模型 / 1 次保存确认，最终 `done:stop`，产物 `docs/evidence/g288/g288-agent-slime.png`，脚本回读中心像素 `#67c95aff`，对话见 `clean-dialogue.md`。模型中途有一个 `shape` 参数写坏，工具回 `invalid_params` 后它下一轮自己补画，没有整轮失败。

## 边界

- 这不是完整画板：没有图层、文字、选区、滤镜、笔刷纹理、压感。
- 矢量级抗锯齿来自像素覆盖率，不是 `SubViewport` 渲染；复杂图形仍会看到像素边缘。
- 商用美术仍应导入资源或接外部生图；这套工具解决的是原型、占位和简单像素素材。
- `undo` 只在同一 `Image` 句柄内有效，不跨 `save`/`load` 持久化；保存后的文件不包含历史。
