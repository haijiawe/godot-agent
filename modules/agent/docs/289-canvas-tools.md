# 289 — 分层画布 `canvas.*`：让 Agent 真正会画，而不是只会点像素

日期：2026-12-10

用户原话：“做吧，把这些做成工具让 agent 用，工具做完整些。之前的工具也看看完整吗”。

G288 的 `image.mutate` 只是一个最小画笔：能画线、画形状、看预览，但没有图层、没有中文文字、没有连通填充、没有真正的导出入口。本轮把它提升为一组独立的语义工具 `canvas.*`，工具面 **123 → 127**。

## 1. 为什么是四个工具，不是二十个

画布需要的动作很多，但不应该变成二十个工具：

| 工具 | 能力位 | 层 | 职责 |
|---|---|---|---|
| `canvas.create` | `resource.write` | T2 | 建分层 RGBA 画布，可把现有图片放到第二层 |
| `canvas.edit` | `resource.write` | T2 | 一条 action 枚举覆盖绘制、文字、图层、变换和历史 |
| `canvas.inspect` | `resource.read` | T1 | 读状态、图层、历史、像素和 PNG 预览 |
| `canvas.export` | `resource.write` | T2 | 扁平化导出 PNG/JPG/WebP，带确认门 |

一个 `CanvasDocument : Resource` 管整个多图层文档，只占一个会话资源句柄。图层不单独发句柄，避免 16 层把 256 个句柄预算吃光。

## 2. `canvas.edit` 的完整动作

一共 21 个动作：

| 类别 | action |
|---|---|
| 绘制 | `stroke`、`shape=line/rect/ellipse/polygon` |
| 填充 | `fill`（矩形/整层）、`flood`（连通区域 + 容差）、`gradient`、`clear` |
| 文字 | `text`（中文、换行、`max_width` 自动换行、字重/字距/行距/对齐） |
| 贴图 | `stamp`（外部图片句柄或路径，缩放/透明度/混合） |
| 图层 | `add_layer`、`select_layer`、`set_layer`、`duplicate_layer`、`remove_layer`、`move_layer`、`merge_layer` |
| 变换 | `resize`、`crop`、`rotate`、`flip` |
| 历史 | `undo`、`redo`（最多 12 步） |

关键实现：

- 绘制在 CPU 上直接光栅化，不依赖 `SubViewport` 或渲染服务，headless 也能跑。
- 中线笔刷用圆盘点集 + 线段插值；多边形扫描线填充；椭圆用隐式方程判定。
- 中文文字走 `TextServer` + `SystemFont`：`font_get_glyph_index` → `font_render_glyph` → `font_get_texture_image`，按 `font_get_glyph_uv_rect/offset/advance` 逐像素混合；默认字体链包含微软雅黑、苹方、Noto Sans CJK。
- `flood` 用扫描线连通填充，`tolerance` 0..255；只在当前层内扩散，不越过描边。
- 每次内容变更前压入快照；`select_layer` 只改活动层，不产生历史。
- `canvas.inspect preview` 返回的 `data.preview.base64` 正是 LLM 视觉链路认识的载荷；`canvas.export` 返回的 `path/absolute_path` 让 Workbench 工具卡能显示缩略图。

## 3. 验证

### 3.1 真实引擎回归

`tests/g289_canvas.py`，headless 真引擎，44/0：

```text
G289_RESULT=PASS passed=44 failed=0
```

覆盖：

- `tools/list` 中四个 canvas 工具可见，总数 127；
- 建画布、默认图层中文名“背景”、加图层、椭圆、中文文字、隐藏/显示文字层；
- 像素回读：椭圆中心 `#3aa655`，文字带非透明像素 > 20；
- `flood`：红色矩形框内蓝色填充，框外保持透明，undo 后恢复透明；
- 图层：透明度混合、复制、移动、改名/改透明度、向下合并、删除；
- 跨工具 `stamp`：`image.mutate` 建 8×8 品红图，`canvas.edit stamp` 放大贴入；
- 变换：32×16 旋转 90° 后 16×32，resize 到 64×48，crop 到 20×16，flip xy；
- 导出：PNG 96×96、JPG、WebP、dry-run 不落盘；
- 错误：无效句柄、未知 action 结构化拒绝。

### 3.2 真实模型

`tests/g289_real_canvas.py` 让真实模型 `trae-cn/deepseek-v4.1-flash-max` 只使用 `canvas.*` 画 128×128 史莱姆并写中文“史莱姆”：

```text
PHASE=done STATUS=done:stop
STEPS=11 TOOL_CALLS=14 IMAGES_SENT=10 APPROVALS=1
CALL canvas.create ok=True
CALL canvas.edit ok=True ×9
CALL canvas.inspect ok=True
CALL canvas.export ok=False   # 第一次没带 overwrite
CALL canvas.export ok=True    # 自己修正后成功
CENTER=#67c95aff
TEXT_BAND_INK=220
G289_REAL_CANVAS=PASS
```

![真实模型用 canvas.* 画的史莱姆](evidence/g289/g289-agent-canvas.png)

模型第一次 `canvas.export` 因为没带 `overwrite=true` 被拒，下一轮自己补上；这说明确认/覆盖门返回的错误是可恢复的，不是把整轮打死。

第一版真实对话还暴露了一个真 bug：默认图层名回读为 `èæ¯`。原因是 C++ 源码里的 `String("背景")` 按 Latin-1 解码 UTF-8 字面量（AGENTS §7.22）；`素材` 和 `" 副本"` 同样中招。三处改为 `String::utf8(...)`，回归新增 `default_layer_name`，最终 build 9 的对话里图层名已是“背景”。

## 4. 边界

- 没有选区/套索、笔刷纹理、滤镜、压感、图层蒙版；不是 Krita/Photoshop 替代品。
- 文字排版是“够用”级：不处理复杂文字整形、竖排、字体文件路径（只用系统字体）。
- 图形是像素光栅，不做抗锯齿超采样；小尺寸图标会有硬边，这符合像素风需求。
- `flood` 只在当前层内扩散；要跨层填色先合并图层。
- 画布历史不持久化；导出后重新加载是新的文档。
- 复杂商用美术仍应导入外部资源或接生图模型；这套工具解决原型、占位、图标和简单像素素材。

## 5. 代码与契约

- 实现：`engine/modules/agent/resource/canvas_tools.cpp` / `.h`
- 契约：`specs/tools/canvas.toml`
- 注册：`engine/modules/agent/register_tools.cpp`（生成物，127 tools）
- 系统提示：`engine/modules/agent/llm/llm_agent.cpp`（画布工作流、中文文字、预览回读）
- 团队策略：`engine/modules/agent/core/team_policy.cpp`（`canvas` bundle；art/concept/model-3d/environment/ui/vfx/tech-art）
- 回归：`tests/g289_canvas.py`、`tests/g289_real_canvas.py`
- 证据：`docs/evidence/g289/`
