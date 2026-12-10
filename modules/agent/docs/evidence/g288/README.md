# G288 画布画笔最小闭环

日期：2026-12-10

用户问：怎么让 Agent 像人一样操控工具画素材；Godot 没有这个吗？

## 做了什么

Godot 有 `Image`、`CanvasItem._draw()`、`Polygon2D`/`Line2D`，但没有“给 Agent 的画布”。这一轮把现有 `image.mutate` 扩成最小画笔，不新增工具：

| 动作 | 用途 |
|---|---|
| `stroke` | 画一笔折线，支持点列、颜色、笔宽、闭合 |
| `shape` | 画线/矩形/椭圆/多边形，支持填充与描边 |
| `preview` | 把当前画布压成 PNG base64 返回给模型 |
| `undo` / `redo` | 一笔一步回滚/重放，最多 12 步 |

`stroke` / `shape` / `undo` / `redo` 默认带 `include_preview=true`，返回 `data.preview.base64`。这正是 `extract_tool_image()` 认识的视觉载荷，所以模型能“画一笔 → 看预览 → 改下一笔”。

## 证据

### 真实模型画的史莱姆

`g288-agent-slime.png`：64×64，真实模型 `trae-cn/deepseek-v4.1-flash-max` 自己用 `create → shape ×5 → stroke → save → get` 画出，8 步 / 11 次工具调用 / 2 张预览进入模型 / 1 次保存确认，最终 `done:stop`。脚本独立回读中心像素 `#67c95aff`。完整消息序列见 `clean-dialogue.md`，chat 存档见 `agent-chats-g288.json`。

![真实模型画的史莱姆](g288-agent-slime-8x.png)

`g288-agent-slime-8x.png` 是同一张图的 8 倍最近邻放大，只用于看清像素，不改变原图。

模型中途把第二个瞳孔调用的 `"rect":` 写坏，工具返回 `invalid_params`；模型下一轮自己补画，没有整轮失败。这说明工具错误可恢复，不是“一次失败全废”。

### 手动画的史莱姆

`g288-slime.png`：256×256，由测试脚本用同一套 `shape` / `stroke` 生成，用于验证比 64×64 更大的画布和更细的高光。

- 身体：椭圆 `#67c95a` + 8px 深绿描边
- 双眼：白色椭圆 + 3px 深绿描边 + 黑色瞳孔
- 嘴：三点折线
- 高光：半透明浅绿椭圆

没有使用外部生图模型。

### 测试

`tests/g288_canvas.py`，真实引擎 headless，15/15：

- create 句柄
- shape 填充 + 128×128 PNG 预览
- stroke 黄色像素
- undo 恢复绿色
- redo 恢复黄色
- dry_run 不落笔
- save 写盘
- 无效句柄拒绝

结果：`G288_RESULT=PASS passed=15 failed=0`。

真实模型回归：`tests/g288_real_canvas.py` 让模型自己画 64×64 史莱姆，`G288_REAL_CANVAS=PASS`；脚本独立回读中心像素，不依赖模型自述。

## 边界

- 没有图层、文字、选区、滤镜、压感。
- 不是 `SubViewport` 矢量渲染，复杂图形仍有像素边缘。
- 商用美术仍要导入资源或接外部生图；这套工具解决原型、占位和简单像素素材。
- `undo` 只在同一 `Image` 句柄内有效，保存后不持久化历史。

## 代码与文档

- 实现：`engine/modules/agent/resource/resource_mutate_tools.cpp`
- 契约：`specs/tools/asset.toml`（`image.mutate` 动作与参数）
- 系统提示：`engine/modules/agent/llm/llm_agent.cpp`（画布工作流）
- 设计说明：`docs/288-canvas-drawing.md`
- 回归：`tests/g288_canvas.py`
- 真实模型回归：`tests/g288_real_canvas.py`
