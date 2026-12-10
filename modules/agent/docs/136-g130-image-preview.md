# G130 Workbench 结果区截图预览

> 状态：**完成（本机真机验收）**。工具结果里的图片不再只显示路径文本：聊天卡片直接渲染缩略图，点开卡片详情可看大图。视觉开关仍只控制“是否把图片发给模型”，与 UI 预览互不影响。

## 1. 问题

`docs/76` 的结果区一直缺“截图/视觉证据”：

- `editor.view screenshot` 返回 `data.absolute_path`，`include_image=true` 时再带 `data.base64`；
- `workspace.read` 的 `mode=bytes` 返回 `data.path` 与 `data.base64`；
- `llm_protocol::tool_result_text()` 为了省上下文会把 `base64` 从文本里删掉，聊天卡片只剩路径和 `image_base64_removed`。

于是模型/用户都能看到“截了一张图”，但 Workbench 里没有画面。G130 把“图片路径”提升成卡片字段，并在 UI 里渲染。

## 2. 实现

`ChatPresentation::build()` 新增 `_result_image_path()`：只接受 `ok=true` 的工具结果，按以下顺序找路径：

1. `data.absolute_path`（编辑器/运行时截图）；
2. `data.path`（`workspace.read bytes`、`runtime.capture save_to`）；
3. `data.preview.path`（有落盘路径的材质预览）；
4. `data.screenshot.absolute_path` / `data.screenshot.path`（`runtime.run` 的嵌套截图）。

路径扩展名必须是 `png/jpg/jpeg/webp`，否则不加字段。卡片新增 `image_path`，不复制 base64，聊天卡片签名也不会被图片字节撑大。

`AgentDock`：

- `_render_cards()` 在工具卡正文后加 `TextureButton`（name `CardImage<index>`），240×135，保持比例；
- 点击缩略图复用 `_open_card_details()`，详情里在文本后 `add_image()`，最大宽度 480；
- `_load_preview_texture()`：`res://` 优先走 `ResourceLoader::load()`（导入后的 `Texture2D`），绝对路径/`user://` 走 `Image::load_from_file()`；文件超过 16 MB 直接跳过，避免一次卡片刷新读入过大文件。

## 3. 验收

`tests/g130_image_preview.py` 用 G126 的 mock SSE：

1. 模型先调 `workspace_read`，参数 `path=res://g130_shot.png`、`mode=bytes`；
2. 工具返回 `data.path` 与 base64，文本层删除 base64；
3. probe 断言 `llm_cards()` 的工具卡有 `image_path`；
4. 断言聊天卡片出现 `CardImage*`，纹理真实为 64×40；
5. 点详情按钮，断言 `CardDetailsDialog` 打开。

结果：

```text
G130_PASS=image_configured
G130_PASS=image_asked
G130_PASS=image_done
G130_PASS=image_card
G130_PASS=image_card_path
G130_PASS=image_preview
G130_PASS=image_preview_texture
G130_PASS=image_preview_size
G130_PASS=image_details
G130_FAILURES=0
G130_RESULT=PASS
```

回归：G126 计划修复/预算、G127 重试、G128 视觉开关、G129 上下文面板、G75 卡片、G6 Workbench 全部 PASS；`tools/check.py` 为 117 tools / 12 capabilities / 138 Python files。

日志：`docs/evidence/g130/`。

## 4. 边界

- 只渲染工具结果里的**可读图片路径**；只有 base64、没有落盘路径的材质预览不会显示（当前 `material.preview` 就属于这种）。
- 路径必须在卡片渲染时仍可读；临时截图被清理后只会显示文本，不会报错。
- 图片在 UI 主线程同步加载；单文件上限 16 MB，没有缩略图缓存，也没有像素级上限。大图/多图会话可能产生一次可感知的刷新耗时。
- 只覆盖工具卡；用户消息里的图片、聊天原文里的 Markdown 图片不渲染。
- 不改变视觉开关与 `image_url` 组装；`image_path` 只进 Workbench 卡片，不进模型上下文。
- 本轮测试用 `workspace.read` 的 `res://` PNG 覆盖路径提取与纹理渲染；`editor.view screenshot` 的 `absolute_path` 分支未单独起真窗口截图，代码路径与前者共用 `_result_image_path()` / `_load_preview_texture()`。
