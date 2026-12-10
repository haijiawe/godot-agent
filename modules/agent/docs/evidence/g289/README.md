# G289 画布工具族证据

日期：2026-12-10

用户要求：“把这些做成工具让 Agent 用，工具做完整些。之前的工具也看看完整吗”。

## 做了什么

新增四个语义工具，工具面 123 → 127：

| 工具 | 能力位 | 层 | 职责 |
|---|---|---|---|
| `canvas.create` | `resource.write` | T2 | 建分层 RGBA 画布，可把现有图片放到第二层 |
| `canvas.edit` | `resource.write` | T2 | 21 个动作：绘制、中文文字、连通填充、图层、变换、历史 |
| `canvas.inspect` | `resource.read` | T1 | 状态、图层、历史、像素、PNG 预览 |
| `canvas.export` | `resource.write` | T2 | 扁平化导出 PNG/JPG/WebP，带确认门 |

不依赖 `SubViewport` 或渲染服务，headless 可跑；绘制是 CPU 光栅化，中文走 `TextServer` + `SystemFont`。

## 真实模型证据

`g289-agent-canvas.png`：128×128，真实模型 `trae-cn/deepseek-v4.1-flash-max` 自己用 `canvas.*` 画出，最终 build 9。

- `PHASE=done STATUS=done:stop`，11 步；
- 14 次工具调用（含第一次未带 `overwrite=true` 的失败导出），10 张预览进入模型，1 次导出确认；
- 模型自己加了“主体”“文字”两个图层，写中文“史莱姆”，中心像素独立回读为 `#67c95aff`，文字带 220 个非透明像素；
- 导出文件 128×128、4276 字节。

![真实模型画的 128×128 中文史莱姆](g289-agent-canvas-4x.png)

上图是原图 4 倍最近邻放大，只为看清像素与中文，不改变原图。

完整消息序列见 `clean-dialogue.md`；ChatStore 原始存档见 `agent-chats-g289.json`（只保留最后一轮，避免前几轮调试混进来）。

## 真机回归

`tests/g289_canvas.py`，真实引擎 headless，**44/0**：

```text
G289_RESULT=PASS passed=44 failed=0
```

覆盖四个工具可见、create、默认图层中文名“背景”、椭圆、中文文字、隐藏/显示文字层、undo/redo、PNG 导出、dry-run、坏句柄、`flood` 连通填充与边界、图层透明度/复制/移动/改名/合并/删除、跨工具 `stamp`、旋转/缩放/裁剪/翻转、JPG/WebP 导出、坏 action。

## 本轮发现并修掉的真问题

第一版真实模型对话里，默认图层名回读为 `èæ¯`——这是 `String("背景")` 把 UTF-8 源码字面量按 Latin-1 解码的经典坑（AGENTS §7.22）。同一类问题还出现在 `素材` 与 `" 副本"`。三处都改成 `String::utf8(...)`，并在回归里加了 `default_layer_name` 断言；最终对话里图层名已经是“背景”。

## 边界

- 没有选区/套索、笔刷纹理、滤镜、压感、3D 贴图绘制。
- 不是矢量绘图，复杂图形仍有像素边缘。
- 商用美术仍要导入资源或接外部生图；这套工具解决原型、占位和简单像素素材。
- `undo` 只在一个画布句柄内有效，导出后不持久化历史。

## 文件

- 实现：`engine/modules/agent/resource/canvas_tools.cpp`
- 契约：`specs/tools/canvas.toml`
- 系统提示：`engine/modules/agent/llm/llm_agent.cpp`
- 设计：`docs/289-canvas-tools.md`
- 工具面复核：`docs/290-tool-surface-audit.md`
- 回归：`tests/g289_canvas.py`
- 真实模型回归：`tests/g289_real_canvas.py`
